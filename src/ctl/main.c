/* ctld: the control daemon (DESIGN.md §8, ARCHIVE.md/ProposedStructure.md §3).
 *
 * Glue only: request parsing/formatting (ctldproto.c) and the in-memory
 * preset/param state (ctldstate.c) are pure and tested; socket framing
 * (sock.c) has no business logic. This file owns the shm attachments, the
 * Unix socket's accept/poll loop, and sd_notify.
 *
 * Single-threaded, SCHED_OTHER (ARCHIVE.md/ProposedStructure.md §2: scheduling for
 * single-threaded daemons goes in the unit file, not code). One poll() loop
 * multiplexes the control socket, a signalfd for SIGTERM/SIGINT (kept
 * blocked at the process level the whole time, so there's no handler and no
 * default-disposition race -- just a readable fd), and a 20 Hz tick for
 * sampling the status block, retrying/repairing the shm attachments,
 * publishing a changed param block (capped at 50/s), and
 * the systemd watchdog.
 *
 * ctld only ATTACHES to shm, never creates a segment, and never exits over
 * shm *state* (DESIGN.md §6, ARCHIVE.md/ProposedStructure.md §5): absent, wrong
 * size, or a restarted audiod are all retried/handled in place, the same as
 * analyzerd. The sole shm-related exit is a permission error (config, not
 * state). On -ESTALE from tbuf_publish (audiod restarted), ctld reattaches
 * and republishes its *full* current state, which is what re-arms audiod's
 * mute gate (ARCHIVE.md/resolved_issues.md C11) -- there is no partial/delta publish.
 *
 * Exit codes are ctld_exit.h, in audiod's/analyzerd's shared scheme. */
#define _GNU_SOURCE

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-daemon.h>

#include "ctld_exit.h"
#include "ctldproto.h"
#include "ctldstate.h"
#include "ctldstore.h"
#include "param.h"
#include "procstat.h"
#include "seqlock.h"
#include "shm.h"
#include "sock.h"
#include "stall.h"
#include "status.h"
#include "tbuf.h"

#define NS_PER_S            1000000000ull
#define CTLD_TICK_MS        50           /* poll() timeout: the 20 Hz tick (ARCHIVE.md/ProposedStructure.md §3) */
#define CTLD_ATTACH_NS      (100ull * 1000000ull) /* shm attach retry (DESIGN.md §6) */
#define CTLD_REPLACED_NS    (1ull * NS_PER_S)     /* shm_seg_replaced check, at most once/s (§9) */
#define CTLD_PUBLISH_MIN_NS (20ull * 1000000ull)  /* param publish cap: 50/s (§3) */
#define CTLD_HEARTBEAT_PUBLISH_NS (1ull * NS_PER_S) /* force a republish attempt at
    least this often, with nothing changed, so an audiod restart's -ESTALE (same shm
    object, new gen -- shm_seg_replaced sees no difference) gets noticed and the full
    state republished even if no SET_* ever triggers a publish attempt again */
#define CTLD_WD_NS          (5ull * NS_PER_S)     /* WATCHDOG=1 (WatchdogSec=10) */
#define CTLD_LIMIT_NS       (10ull * NS_PER_S)    /* rate-limited log lines */

static struct {
    int sigfd;
    struct sock_server srv;
    struct ctld_state state;
    const char *dir; /* $STATE_DIRECTORY, or NULL: bypass/ceiling don't persist */

    /* audiod -> ctld status block: we only read it */
    struct shm_seg status_seg;
    struct seqlock_reader status_rd;
    int status_attached;
    int have_status;
    struct status_block last_status;
    uint64_t next_status_attach;
    struct stall status_stall; /* "is the heartbeat still moving?" (src/common/stall.h) */
    uint64_t next_replaced_status;

    /* ctld -> audiod param block: we are its sole producer */
    struct shm_seg param_seg;
    struct tbuf_producer param_prod;
    int param_attached;
    int need_publish;
    uint64_t next_param_attach;
    uint64_t next_publish;
    uint64_t next_replaced_param;
    uint64_t next_heartbeat_publish;
    uint64_t publishes;

    /* the heartbeat line (procstat.h) */
    uint64_t start_ns;
    uint64_t requests; /* socket requests handled, since start */

    uint64_t lim_status, lim_param, lim_misc, lim_save; /* rate-limited log lines */
} g;

__attribute__((format(printf, 2, 3)))
static void logmsg(const char *lvl, const char *fmt, ...) {
    va_list ap;

    fputs(lvl, stderr);
    fputs("ctld: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* CLOCK_MONOTONIC only fails for an unsupported clock id; main checks it
 * once at startup, so a failure here can't happen. Returns 0 if it does. */
static uint64_t now_ns(void) {
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * NS_PER_S + (uint64_t)ts.tv_nsec;
}

static void notify(const char *state) {
    int r = sd_notify(0, state);

    if (r < 0)
        logmsg(SD_ERR, "sd_notify: %s", strerror(-r));
}

/* 1 if a rate-limited line may be logged now. */
static int limit(uint64_t *next, uint64_t now) {
    if (now < *next)
        return 0;
    *next = now + CTLD_LIMIT_NS;
    return 1;
}

/* ===================================================================== */
/* Status block (audiod -> ctld): attach, sample, detect a replace        */
/* ===================================================================== */

static void status_detach(void) {
    int r = shm_seg_close(&g.status_seg);

    if (r < 0)
        logmsg(SD_ERR, "shm close %s: %s", SHM_STATUS_NAME, strerror(-r));
    memset(&g.status_seg, 0, sizeof(g.status_seg));
    memset(&g.status_rd, 0, sizeof(g.status_rd));
    memset(&g.status_stall, 0, sizeof(g.status_stall));
    g.status_attached = 0;
    g.have_status = 0;
}

/* Returns 0 (attached, or retrying later) or an exit code. */
static int status_attach(uint64_t now) {
    int r;

    if (now < g.next_status_attach)
        return 0;
    g.next_status_attach = now + CTLD_ATTACH_NS;

    r = shm_seg_attach(&g.status_seg, SHM_STATUS_NAME,
                       seqlock_bytes(sizeof(struct status_block)), 0);
    if (r == -EACCES || r == -EPERM) {
        logmsg(SD_ERR, "status block %s: %s (not running as the segment's owner, or a "
               "foreign segment; F9)", SHM_STATUS_NAME, strerror(-r));
        return CTLD_EXIT_SHM_PERM;
    }
    if (r == -ENOENT || r == -EPROTO) {
        memset(&g.status_seg, 0, sizeof(g.status_seg));
        if (limit(&g.lim_status, now))
            logmsg(SD_INFO, "waiting for audiod: status block %s (%s)", SHM_STATUS_NAME,
                   strerror(-r));
        return 0;
    }
    if (r < 0) {
        memset(&g.status_seg, 0, sizeof(g.status_seg));
        logmsg(SD_ERR, "status block %s: attach: %s", SHM_STATUS_NAME, strerror(-r));
        return CTLD_EXIT_INTERNAL;
    }

    r = seqlock_reader_attach(&g.status_rd, g.status_seg.base, sizeof(struct status_block));
    if (r == -EPROTO) {
        /* audiod hasn't initialised the header yet. */
        status_detach();
        if (limit(&g.lim_status, now))
            logmsg(SD_INFO, "waiting for audiod: status block %s (header not ready)",
                   SHM_STATUS_NAME);
        return 0;
    }
    if (r < 0) {
        logmsg(SD_ERR, "status reader attach: %s", strerror(-r));
        status_detach();
        return CTLD_EXIT_INTERNAL;
    }

    g.status_attached = 1;
    stall_init(&g.status_stall); /* arms on the first observed heartbeat change */
    g.next_replaced_status = now + CTLD_REPLACED_NS;
    logmsg(SD_INFO, "attached to status block %s (gen %u)", SHM_STATUS_NAME, g.status_rd.gen);
    return 0;
}

/* Samples the status block into g.last_status. */
static void poll_status(void) {
    int r = seqlock_read(&g.status_rd, &g.last_status);

    if (r == 0)
        g.have_status = 1;
    /* -ESTALE: audiod restarted; same mapping, still the live object, dst
     * untouched. -EAGAIN: a write overlapped every retry. Either way
     * g.last_status (and so the heartbeat check_status_replaced tracks)
     * stands at its last good value -- counted as no progress, same as
     * stall.h's own note for exactly this seqlock-reading pattern. */
}

/* A segment audiod unlinked and recreated looks, through our now-orphaned
 * old mapping, exactly like a live one that stopped advancing: seqlock_read
 * keeps "succeeding" trivially against frozen-but-well-formed memory, so
 * reading success can't be the progress signal (that was the bug here: an
 * idle/last-read timer never actually went idle). The heartbeat itself is
 * the real signal -- reuse stall.h's detector (built for the same "is
 * audiod's status block still moving" question on audiod's own watchdog
 * thread) and only pay for shm_seg_replaced's stat() once it says no. */
static void check_status_replaced(uint64_t now) {
    int r;

    if (!g.status_attached)
        return;
    if (!stall_check(&g.status_stall, g.last_status.heartbeat, now, NULL))
        return;
    if (now < g.next_replaced_status)
        return;
    g.next_replaced_status = now + CTLD_REPLACED_NS;

    r = shm_seg_replaced(&g.status_seg);
    if (r == 1) {
        logmsg(SD_INFO, "status block %s replaced: reattaching", SHM_STATUS_NAME);
        status_detach();
        g.next_status_attach = now;
    } else if (r < 0 && limit(&g.lim_misc, now)) {
        logmsg(SD_ERR, "status block %s: replaced check: %s", SHM_STATUS_NAME, strerror(-r));
    }
}

/* ===================================================================== */
/* Param block (ctld -> audiod): attach, publish on change, detect a      */
/* replace                                                                */
/* ===================================================================== */

static void param_detach(void) {
    int r = shm_seg_close(&g.param_seg);

    if (r < 0)
        logmsg(SD_ERR, "shm close %s: %s", SHM_PARAM_NAME, strerror(-r));
    memset(&g.param_seg, 0, sizeof(g.param_seg));
    memset(&g.param_prod, 0, sizeof(g.param_prod));
    g.param_attached = 0;
}

/* Returns 0 (attached, or retrying later) or an exit code. On attach, the
 * current state is queued for a full (re)publish. */
static int param_attach(uint64_t now) {
    int r;

    if (now < g.next_param_attach)
        return 0;
    g.next_param_attach = now + CTLD_ATTACH_NS;

    r = shm_seg_attach(&g.param_seg, SHM_PARAM_NAME, tbuf_bytes(sizeof(struct param_block)), 1);
    if (r == -EACCES || r == -EPERM) {
        logmsg(SD_ERR, "param block %s: %s (not running as the segment's owner, or a "
               "foreign segment; F9)", SHM_PARAM_NAME, strerror(-r));
        return CTLD_EXIT_SHM_PERM;
    }
    if (r == -ENOENT || r == -EPROTO) {
        memset(&g.param_seg, 0, sizeof(g.param_seg));
        if (limit(&g.lim_param, now))
            logmsg(SD_INFO, "waiting for audiod: param block %s (%s)", SHM_PARAM_NAME,
                   strerror(-r));
        return 0;
    }
    if (r < 0) {
        memset(&g.param_seg, 0, sizeof(g.param_seg));
        logmsg(SD_ERR, "param block %s: attach: %s", SHM_PARAM_NAME, strerror(-r));
        return CTLD_EXIT_INTERNAL;
    }

    r = tbuf_producer_attach(&g.param_prod, g.param_seg.base, sizeof(struct param_block));
    if (r == -EPROTO || r == -EAGAIN) {
        /* Header not initialised yet, or audiod mid-swap: try again soon. */
        param_detach();
        if (r == -EAGAIN)
            g.next_param_attach = now;
        return 0;
    }
    if (r < 0) {
        logmsg(SD_ERR, "param block producer attach: %s", strerror(-r));
        param_detach();
        return CTLD_EXIT_INTERNAL;
    }

    g.param_attached = 1;
    g.need_publish = 1;
    g.next_publish = now;
    g.next_replaced_param = now + CTLD_REPLACED_NS;
    logmsg(SD_INFO, "attached to param block %s (gen %u)", SHM_PARAM_NAME, g.param_prod.gen);
    return 0;
}

/* Unlike status, a producer has no natural "it's still alive" signal to
 * gate this on (ctld only publishes on change, so long idle gaps are
 * normal, not suspicious) -- just check at most once a second regardless. */
static void check_param_replaced(uint64_t now) {
    int r;

    if (!g.param_attached || now < g.next_replaced_param)
        return;
    g.next_replaced_param = now + CTLD_REPLACED_NS;

    r = shm_seg_replaced(&g.param_seg);
    if (r == 1) {
        logmsg(SD_INFO, "param block %s replaced: reattaching", SHM_PARAM_NAME);
        param_detach();
        g.next_param_attach = now;
        g.need_publish = 1;
    } else if (r < 0 && limit(&g.lim_misc, now)) {
        logmsg(SD_ERR, "param block %s: replaced check: %s", SHM_PARAM_NAME, strerror(-r));
    }
}

/* Publishes the full current state (DESIGN.md §8: ctld is the sole
 * producer and always republishes in full, never a delta). */
static void publish_param(uint64_t now) {
    struct param_block p;

    ctld_state_current(&g.state, &p, NULL);
    memcpy(tbuf_producer_slot(&g.param_prod), &p, sizeof p);
    if (tbuf_publish(&g.param_prod) == -ESTALE) {
        logmsg(SD_INFO, "param block re-initialised (audiod restarted): reattaching, "
               "will republish in full");
        param_detach();
        g.next_param_attach = now;
        g.need_publish = 1;
        return;
    }
    g.need_publish = 0;
    g.publishes++;
    g.next_publish = now + CTLD_PUBLISH_MIN_NS;
}

/* ===================================================================== */
/* Protocol glue: ctldproto.c <-> ctldstate.c                             */
/* ===================================================================== */

/* Best-effort: a disk hiccup is logged (rate-limited), never fails the
 * client's request. No-op if $STATE_DIRECTORY wasn't set (g.dir NULL). */
static void save_state(uint64_t now) {
    int r;

    if (!g.dir)
        return;
    r = ctldstore_save(g.dir, g.state.bypass, g.state.ceiling_dbfs);
    if (r != 0 && limit(&g.lim_save, now))
        logmsg(SD_ERR, "state save %s/%s: %s", g.dir, CTLDSTORE_NAME, strerror(-r));
}

/* Parses line and formats exactly one response into resp (resp_sz bytes).
 * Returns resp's formatted length, or a negative ctldproto.h error (which
 * the caller turns into a generic internal-error reply -- not expected in
 * normal use, since resp_sz is always SOCK_LINE_MAX and every name/preset
 * ctld formats back is one it already validated on the way in). A
 * successful SET_* marks the param block for republishing and saves
 * bypass/ceiling to $STATE_DIRECTORY, if set (ctldstore.h). */
static int handle_request(const char *line, char *resp, size_t resp_sz, uint64_t now) {
    struct ctld_request req;
    struct param_block p;
    char name[CTLD_NAME_MAX + 1];
    const char *names[CTLD_PRESET_MAX];
    size_t n;

    g.requests++;
    if (ctld_proto_parse(line, &req) != 0)
        return ctld_proto_fmt_err(resp, resp_sz, CTLD_ERR_BAD_REQUEST, "bad request");

    switch (req.type) {
    case CTLD_REQ_GET_PRESET:
        ctld_state_current(&g.state, &p, name);
        return ctld_proto_fmt_preset(resp, resp_sz, name, &p);

    case CTLD_REQ_SET_PRESET:
        if (ctld_state_set_preset(&g.state, req.name) != 0)
            return ctld_proto_fmt_err(resp, resp_sz, CTLD_ERR_UNKNOWN_PRESET,
                                      "no such preset");
        g.need_publish = 1;
        save_state(now);
        return ctld_proto_fmt_ok(resp, resp_sz);

    case CTLD_REQ_SET_BYPASS:
        if (ctld_state_set_bypass(&g.state, req.bypass) != 0)
            return ctld_proto_fmt_err(resp, resp_sz, CTLD_ERR_INVALID_VALUE,
                                      "bad bypass value");
        g.need_publish = 1;
        save_state(now);
        return ctld_proto_fmt_ok(resp, resp_sz);

    case CTLD_REQ_SET_CEILING:
        if (ctld_state_set_ceiling(&g.state, req.ceiling_dbfs) != 0)
            return ctld_proto_fmt_err(resp, resp_sz, CTLD_ERR_INVALID_VALUE,
                                      "bad ceiling value");
        g.need_publish = 1;
        save_state(now);
        return ctld_proto_fmt_ok(resp, resp_sz);

    case CTLD_REQ_GET_METERS:
        if (!g.have_status)
            return ctld_proto_fmt_err(resp, resp_sz, CTLD_ERR_NO_STATUS,
                                      "status not available yet");
        return ctld_proto_fmt_meters(resp, resp_sz, &g.last_status);

    case CTLD_REQ_LIST_PRESETS:
        n = ctld_state_list_presets(&g.state, names, CTLD_PRESET_MAX);
        return ctld_proto_fmt_presets(resp, resp_sz, names, n);
    }
    return ctld_proto_fmt_err(resp, resp_sz, CTLD_ERR_BAD_REQUEST, "bad request"); /* unreachable */
}

/* ===================================================================== */
/* Main loop                                                             */
/* ===================================================================== */

static void status_line(void) {
    char buf[256];
    char name[CTLD_NAME_MAX + 1];
    int n;

    ctld_state_current(&g.state, NULL, name);
    n = snprintf(buf, sizeof buf,
                "STATUS=status %s, param %s, preset %s, bypass %u, ceiling %.1f dBFS, "
                "%llu published",
                g.status_attached ? (g.have_status ? "live" : "attached") : "waiting",
                g.param_attached ? "live" : "waiting", name, g.state.bypass,
                g.state.ceiling_dbfs, (unsigned long long)g.publishes);
    if (n > 0)
        notify(buf);
}

/* The soak's heartbeat line (procstat.h). fds includes the clients'
 * sockets, so a leak there shows as a climb. */
static void heartbeat_log(uint64_t now) {
    char res[64];
    int rss_err, fds_err;

    procstat_fmt(res, sizeof res, &rss_err, &fds_err);
    if (rss_err)
        logmsg(SD_ERR, "heartbeat: /proc/self/statm: %s", strerror(-rss_err));
    if (fds_err)
        logmsg(SD_ERR, "heartbeat: /proc/self/fd: %s", strerror(-fds_err));
    logmsg(SD_INFO, "heartbeat uptime=%llus %s requests=%llu published=%llu",
           (unsigned long long)((now - g.start_ns) / NS_PER_S), res,
           (unsigned long long)g.requests, (unsigned long long)g.publishes);
}

static int run(void) {
    struct pollfd pfds[1 + SOCK_POLL_FDS]; /* [0] signalfd, [1..] sock_server's own */
    struct signalfd_siginfo si;
    char line[SOCK_LINE_MAX], resp[SOCK_LINE_MAX];
    uint64_t now, next_wd, next_hb = g.start_ns + HEARTBEAT_FIRST_NS;
    ssize_t rs;
    int n, r, pr;
    size_t i;

    now = now_ns();
    next_wd = now;
    g.next_heartbeat_publish = now;

    for (;;) {
        pfds[0].fd = g.sigfd;
        pfds[0].events = POLLIN;
        sock_server_poll_fds(&g.srv, &pfds[1]);

        n = poll(pfds, 1 + SOCK_POLL_FDS, CTLD_TICK_MS);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            logmsg(SD_ERR, "poll: %s", strerror(errno));
            return CTLD_EXIT_INTERNAL;
        }

        if (pfds[0].revents & POLLIN) {
            rs = read(g.sigfd, &si, sizeof si);
            if (rs == (ssize_t)sizeof si) {
                logmsg(SD_INFO, "%s: stopping", strsignal((int)si.ssi_signo));
                return CTLD_EXIT_OK;
            }
        }

        if (pfds[1].revents & POLLIN)
            sock_server_accept(&g.srv);

        for (i = 0; i < SOCK_MAX_CLIENTS; i++) {
            if (pfds[2 + i].revents == 0)
                continue;
            for (;;) {
                r = sock_server_service(&g.srv, i, line, sizeof line);
                if (r <= 0)
                    break;
                n = handle_request(line, resp, sizeof resp, now);
                if (n < 0)
                    snprintf(resp, sizeof resp, "ERR %d internal", CTLD_ERR_BAD_REQUEST);
                pr = sock_server_reply(&g.srv, i, resp);
                if (pr != 0)
                    break; /* still draining a slow write, or the client died: resume later */
            }
        }

        now = now_ns();
        if (!g.status_attached && (r = status_attach(now)) != 0)
            return r;
        if (g.status_attached) {
            poll_status();
            check_status_replaced(now);
        }
        if (!g.param_attached && (r = param_attach(now)) != 0)
            return r;
        if (g.param_attached) {
            check_param_replaced(now);
            if (now >= g.next_heartbeat_publish) {
                /* Nothing may ever change again after the first SET_*, so
                 * without this, an audiod restart that reuses the same shm
                 * object (just a new gen -- shm_seg_replaced sees no
                 * difference) would never get noticed: tbuf_publish() is the
                 * only place -ESTALE surfaces, and it's never called again
                 * once need_publish stays 0. Forcing one here, well under
                 * the 50/s cap, guarantees that within a second. */
                g.need_publish = 1;
                g.next_heartbeat_publish = now + CTLD_HEARTBEAT_PUBLISH_NS;
            }
            /* check_param_replaced() can itself detach (a replaced segment)
             * and set need_publish, so g.param_attached must be rechecked
             * here -- it's not the redundant twin of the outer "if" it looks
             * like, that guard is for the state as of before this call. */
            if (g.param_attached && g.need_publish && now >= g.next_publish)
                publish_param(now);
        }

        if (now >= next_wd) {
            notify("WATCHDOG=1");
            status_line();
            next_wd = now + CTLD_WD_NS;
        }
        if (now >= next_hb) {
            heartbeat_log(now);
            next_hb = now + HEARTBEAT_EVERY_NS;
        }
    }
}

static void usage(const char *argv0) {
    fprintf(stderr, "usage: %s [--socket PATH]\n"
            "  PATH defaults to $RUNTIME_DIRECTORY/ctld.sock (systemd RuntimeDirectory=)\n",
            argv0);
}

/* First ':'-separated entry of $RUNTIME_DIRECTORY, or NULL. */
static const char *runtime_dir(void) {
    static char buf[PATH_MAX];
    const char *s = getenv("RUNTIME_DIRECTORY");
    size_t n;

    if (!s)
        return NULL;
    n = strcspn(s, ":");
    if (n == 0 || n >= sizeof buf)
        return NULL;
    memcpy(buf, s, n);
    buf[n] = '\0';
    return buf;
}

/* First ':'-separated entry of $STATE_DIRECTORY, or NULL. Unlike
 * analyzerd's StateDirectory (required, for the graded storelog), this one
 * is optional: bypass/ceiling persistence is "do only if wanted"
 * (final_plan.md), so a NULL here just means ctld runs as it always has. */
static const char *state_dir(void) {
    static char buf[PATH_MAX];
    const char *s = getenv("STATE_DIRECTORY");
    size_t n;

    if (!s)
        return NULL;
    n = strcspn(s, ":");
    if (n == 0 || n >= sizeof buf)
        return NULL;
    memcpy(buf, s, n);
    buf[n] = '\0';
    return buf;
}

int main(int argc, char **argv) {
    static const struct option opts[] = {
        { "socket", required_argument, NULL, 's' },
        { NULL, 0, NULL, 0 },
    };
    sigset_t sigs;
    struct timespec ts;
    char path_buf[192];
    const char *path = NULL;
    int c, r, rc = CTLD_EXIT_INTERNAL;

    g.sigfd = -1;

    while ((c = getopt_long(argc, argv, "s:", opts, NULL)) != -1) {
        if (c == 's' && optarg[0] != '\0') {
            path = optarg;
        } else {
            usage(argv[0]);
            return CTLD_EXIT_INTERNAL;
        }
    }
    if (optind != argc) {
        usage(argv[0]);
        return CTLD_EXIT_INTERNAL;
    }
    if (!path) {
        const char *dir = runtime_dir();

        if (!dir) {
            logmsg(SD_ERR, "no socket path: pass --socket or set RuntimeDirectory=");
            usage(argv[0]);
            return CTLD_EXIT_INTERNAL;
        }
        if ((size_t)snprintf(path_buf, sizeof(path_buf), "%s/ctld.sock", dir) >=
            sizeof(path_buf)) {
            logmsg(SD_ERR, "RuntimeDirectory path too long: %s", dir);
            return CTLD_EXIT_INTERNAL;
        }
        path = path_buf;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        logmsg(SD_ERR, "CLOCK_MONOTONIC: %s", strerror(errno));
        return CTLD_EXIT_INTERNAL;
    }
    g.start_ns = (uint64_t)ts.tv_sec * NS_PER_S + (uint64_t)ts.tv_nsec;

    /* Kept blocked for the life of the process; only ever consumed via the
     * signalfd below, so there is no handler and no default-disposition
     * race (no handlers, synchronous signal handling, same as
     * audiod/analyzerd's sigtimedwait). */
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);
    if (sigprocmask(SIG_BLOCK, &sigs, NULL) != 0) {
        logmsg(SD_ERR, "sigprocmask: %s", strerror(errno));
        return CTLD_EXIT_INTERNAL;
    }
    g.sigfd = signalfd(-1, &sigs, SFD_NONBLOCK | SFD_CLOEXEC);
    if (g.sigfd < 0) {
        logmsg(SD_ERR, "signalfd: %s", strerror(errno));
        return CTLD_EXIT_INTERNAL;
    }

    ctld_state_init(&g.state);

    g.dir = state_dir();
    if (!g.dir) {
        logmsg(SD_INFO, "no StateDirectory=: bypass/ceiling will not persist "
               "across a restart");
    } else {
        uint32_t bypass;
        double ceiling;
        int r2 = ctldstore_load(g.dir, &bypass, &ceiling);

        if (r2 == 0) {
            ctld_state_set_bypass(&g.state, bypass);
            ctld_state_set_ceiling(&g.state, ceiling);
            logmsg(SD_INFO, "restored bypass=%u ceiling=%.1f dBFS from %s/%s",
                   bypass, ceiling, g.dir, CTLDSTORE_NAME);
        } else if (r2 == -ENOENT) {
            logmsg(SD_INFO, "no saved state in %s: starting from preset "
                   "defaults", g.dir);
        } else {
            logmsg(SD_WARNING, "saved state %s/%s: %s: starting from preset "
                   "defaults", g.dir, CTLDSTORE_NAME,
                   r2 == -EINVAL ? "invalid file" : strerror(-r2));
        }
    }

    r = sock_server_open(&g.srv, path);
    if (r < 0) {
        logmsg(SD_ERR, "control socket %s: %s", path, strerror(-r));
        rc = CTLD_EXIT_SOCK_SETUP;
        goto cleanup;
    }
    logmsg(SD_INFO, "listening on %s", path);

    /* ctld's own readiness doesn't wait on audiod (ARCHIVE.md/ProposedStructure.md §2:
     * ctld is ordered after audiod under Type=notify, so waiting for
     * audiod's unmute here would deadlock -- it needs ctld's own
     * READY=1 first). The shm attachments are retried in run()'s loop. */
    notify("READY=1\nSTATUS=waiting for audiod");

    rc = run();

cleanup:
    sock_server_close(&g.srv);
    if (g.sigfd >= 0)
        close(g.sigfd);
    status_detach();
    param_detach();
    return rc;
}
