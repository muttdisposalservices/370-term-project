/* analyzerd: Source-vs-System analysis daemon (ARCHIVE.md/ProposedStructure.md §3,
 * §4, ARCHIVE.md/plan.md F6, F10 (analyzerd), Mechanism D).
 *
 * Glue only: the estimator (gccphat.c) and the summary (summary.c) are
 * pure and tested. This file owns the ring attachment, the analysis
 * window, the storage log, signals and sd_notify.
 *
 * Single-threaded, SCHED_OTHER. Core 2 comes from the unit's
 * CPUAffinity=2, not from code (F6). The loop sleeps in sigtimedwait, so
 * SIGTERM/SIGINT are taken synchronously and stop it with exit 0.
 *
 * Per tick: attach the ring if needed (retry; exit 21 on a permission
 * error), read up to a few 8192-frame hops into the sliding history, and
 * run GCC-PHAT on the newest 32768 frames whenever the hop has Source above
 * the level gate. Once the delay is trusted, the transfer function (xfer.c)
 * compares that System window with Source delayed by it, taken from the
 * same history. Once a second, append one summary record to the storage
 * log. Storage errors are counted and logged, never fatal.
 *
 * EQ: each hop's Source is run through the EQ audiod applies (the last
 * coefficients we published; flat after an audiod start) before it enters
 * the history, so H(f) measures room + mic, never the EQ. The solver
 * (eqsolve.c) turns H(f) into band gains, eqdesign.c turns those into
 * biquads, and they are published to /dspunit-coeff at most once a second.
 * An audiod restart, or our own, republishes the current gains. They are
 * saved in the state dir (eqstore.h) at most once a minute after the
 * solver moves them, and on stop, and restored at start.
 *
 * Bypass: audiod's status block says when it plays Source around the EQ.
 * Then the Source copy runs unfiltered too and the solver is frozen. Each
 * change resets the window and H(f) and drops the next
 * AZ_BYPASS_SETTLE_HOPS hops, which may still hold the other state.
 *
 * Exit codes are ARCHIVE.md/plan.md F10 (analyzerd), analyzerd_exit.h. */
#define _GNU_SOURCE

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-daemon.h>

#include "analyzerd_exit.h"
#include "biquad.h"
#include "eqdesign.h"
#include "eqsolve.h"
#include "eqstore.h"
#include "gccphat.h"
#include "miccurve.h"
#include "peerwatch.h"
#include "procstat.h"
#include "ring.h"
#include "seqlock.h"
#include "shm.h"
#include "status.h"
#include "storelog.h"
#include "summary.h"
#include "tbuf.h"
#include "xfer.h"

#define AZ_RATE        96000.0
#define AZ_N           32768u  /* analysis window (341 ms, F5) */
#define AZ_HOP         8192u   /* ≈ 11.7 analyses/s */
#define AZ_MAX_LAG     9600u   /* 100 ms delay search (ring sizing, §3) */
#define AZ_ALPHA       (1.0 / 8.0) /* ≈ 0.7 s smoothing at 11.7 hops/s */
#define AZ_BAND_LO_HZ  100.0   /* trusted band (§7.1) */
#define AZ_BAND_HI_HZ  8000.0
#define AZ_SRC_GATE    0.0031622776601683794 /* -50 dBFS Source RMS per hop */
#define AZ_HIST        (AZ_N + 2u * AZ_HOP) /* window + delayed-Source history */
#define AZ_H_ALPHA     (1.0 / 32.0) /* ≈ 2.7 s H(f) smoothing (§4: heavy) */
#define AZ_PEAK_MIN    0.3     /* GCC-PHAT peak to trust the delay */
#define AZ_REALIGN     2.0     /* frames of delay change that reset H(f) */
#define AZ_TRUST_COH   0.5     /* band coherence shown as trusted (STATUS) */
#define AZ_HOPS_PER_TICK 4u
/* Hops dropped after a bypass change. At 20 ms ticks we read the ring at
 * most about one hop behind the status block, so two hops clear it. */
#define AZ_BYPASS_SETTLE_HOPS 2u
#define AZ_LOG_NAME    "levels.dlog"

#define NS_PER_S       1000000000ull
#define AZ_TICK_NS     20000000L           /* loop wake interval */
#define AZ_ATTACH_NS   (1ull * NS_PER_S)   /* ring attach retry */
#define AZ_IDLE_NS     (2ull * NS_PER_S)   /* no data: check for a replaced segment */
#define AZ_RECORD_NS   (1ull * NS_PER_S)   /* one storage record a second */
#define AZ_WD_NS       (5ull * NS_PER_S)   /* WATCHDOG=1 (WatchdogSec=10) */
#define AZ_REOPEN_NS   (5ull * NS_PER_S)   /* storage log open retry */
#define AZ_LIMIT_NS    (10ull * NS_PER_S)  /* rate-limited log lines */
#define AZ_PUBLISH_NS  (1ull * NS_PER_S)   /* at most one EQ publish (§3) */
#define AZ_SAVE_NS     (60ull * NS_PER_S)  /* at most one EQ gains save (SD wear) */

_Static_assert(AZ_N % AZ_HOP == 0, "window must be whole hops");
_Static_assert(AZ_MAX_LAG < AZ_N / 2, "gcc_init needs max_lag < n / 2");
_Static_assert(AZ_HIST % AZ_HOP == 0, "history must be whole hops");
/* A delay estimate is at most max_lag + 0.5 frames, so lround gives at most
 * max_lag + 1: the Source window that far back must still be in history. */
_Static_assert(AZ_HIST - AZ_N > AZ_MAX_LAG + 1, "history must hold the delay");

static struct {
    const char *dir;

    /* ring */
    struct shm_seg seg;
    struct ring_reader rd;
    int attached;
    int attach_err;          /* last retryable attach error, logged once */
    uint64_t dropped_seen;   /* rd.dropped already counted */
    uint64_t next_attach, last_data, next_replaced;

    /* analysis */
    float *win;              /* AZ_HIST interleaved frames, oldest first */
    float *hop;              /* AZ_HOP interleaved frames */
    size_t fill;             /* frames in win */
    struct gcc gcc;
    struct gcc_est last;
    int have_last;
    struct xfer xf;
    struct xfer_est hlast;
    int have_h;
    long h_delay;            /* frames H(f) is aligned by; -1 = not yet */
    unsigned long h_updates; /* H(f) updates since its last reset */
    struct summary sum;

    /* EQ */
    struct eq_design eqd;
    struct shm_seg cseg;
    struct tbuf_producer prod;
    int c_attached;
    uint64_t next_c_attach;
    int need_publish;        /* republish eq_db: audiod is on something else */
    uint64_t next_publish;
    uint64_t publishes;      /* since start */
    double eq_db[EQ_BANDS];  /* band gains of the last publish */
    struct eq_coefs eq_cur;  /* what audiod applies, as far as we know */
    struct eq_state eqs;     /* the Source copy's filter state */
    double *src_eq;          /* AZ_HOP Source samples being filtered */
    enum eqs_result eq_result;
    int eq_dirty;            /* the solver moved eq_db since the last save */
    uint64_t next_save;
    uint64_t save_fail;      /* failed saves, since start */

    /* audiod's status block: read for bypass only */
    struct shm_seg sseg;
    struct seqlock_reader srd;
    int s_attached;
    int have_status;         /* a read has succeeded since the last attach */
    int bypass;              /* audiod's EQ bypass, as last read */
    unsigned settle;         /* hops still to drop after a bypass change */
    uint64_t next_s_attach;

    /* storage */
    struct storelog log;
    uint64_t next_open;
    uint64_t store_fail;     /* records not written, since start */

    /* audiod liveness and the heartbeat line's counters, since start */
    struct peerwatch pw;     /* survives detach/reattach: an outage spans them */
    uint64_t last_hb;        /* audiod's heartbeat at the last good status read */
    uint64_t start_ns;
    uint64_t hops;           /* hops read from the ring */
    uint64_t frames_dropped; /* frames lost to falling behind the ring */
    uint64_t audiod_downs;   /* outages seen (peerwatch DOWN) */
    uint64_t audiod_restarts; /* new audiods seen on the ring */

    /* rate limits */
    uint64_t lim_ring, lim_est, lim_align, lim_store, lim_misc, lim_eq, lim_status, lim_save;
} g;

__attribute__((format(printf, 2, 3)))
static void logmsg(const char *lvl, const char *fmt, ...) {
    va_list ap;

    fputs(lvl, stderr);
    fputs("analyzerd: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* 1 if a rate-limited line may be logged now. */
static int limit(uint64_t *next, uint64_t now) {
    if (now < *next)
        return 0;
    *next = now + AZ_LIMIT_NS;
    return 1;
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

/* Logs an audiod liveness change (peerwatch.h): the soak's daemon-side
 * detection and recovery of an audiod outage. how is NULL for a frozen
 * heartbeat, age_ns its age. */
static void peer_log(enum peer_event ev, uint64_t age_ns, const char *how) {
    if (ev == PEER_DOWN) {
        g.audiod_downs++;
        if (how)
            logmsg(SD_WARNING, "audiod down: %s; analysis paused, EQ held", how);
        else
            logmsg(SD_WARNING, "audiod down: status heartbeat unchanged for %llu ms; "
                   "analysis paused, EQ held", (unsigned long long)(age_ns / 1000000u));
    } else if (ev == PEER_BACK) {
        logmsg(SD_INFO, "audiod back after %llu ms", (unsigned long long)(age_ns / 1000000u));
    }
}

/* A new audiod gen was seen, however it showed. */
static void peer_restarted(uint64_t now) {
    peer_log(peerwatch_restarted(&g.pw, now), 0, "restarted in place (new gen)");
}

/* ===================================================================== */
/* Storage log (ARCHIVE.md/plan.md Mechanism D): never fatal                        */
/* ===================================================================== */

static void store_open(uint64_t now) {
    struct storelog_recovery rec;
    int r;

    g.next_open = now + AZ_REOPEN_NS;
    r = storelog_open(&g.log, g.dir, AZ_LOG_NAME, NULL, &rec);
    if (r < 0) {
        if (limit(&g.lim_store, now))
            logmsg(SD_ERR, "storage log %s/%s: open: %s (retrying every %llu s, "
                   "%llu records lost so far)", g.dir, AZ_LOG_NAME, strerror(-r),
                   (unsigned long long)(AZ_REOPEN_NS / NS_PER_S),
                   (unsigned long long)g.store_fail);
        return;
    }
    logmsg(SD_INFO, "storage log %s/%s: %llu records recovered, %lld torn-tail "
           "bytes truncated%s, next seq %llu", g.dir, AZ_LOG_NAME,
           (unsigned long long)rec.records, (long long)rec.truncated,
           rec.quarantined ? ", corrupt file quarantined" : "",
           (unsigned long long)g.log.next_seq);
}

static void store_close(void) {
    int r = storelog_close(&g.log);

    if (r < 0)
        logmsg(SD_ERR, "storage log close: %s", strerror(-r));
}

/* Encodes and appends the second's summary, then resets it. */
static void store_record(uint64_t now) {
    uint8_t buf[SUMMARY_V1_LEN];
    struct timespec rt;
    uint64_t rt_ns = 0;
    uint32_t len;
    int r;

    if (clock_gettime(CLOCK_REALTIME, &rt) == 0)
        rt_ns = (uint64_t)rt.tv_sec * NS_PER_S + (uint64_t)rt.tv_nsec;
    else if (limit(&g.lim_misc, now))
        logmsg(SD_ERR, "CLOCK_REALTIME: %s (recording 0)", strerror(errno));
    len = summary_encode(&g.sum, rt_ns, now, AZ_RATE, buf);
    summary_reset(&g.sum);

    if (!g.log.is_open && now >= g.next_open)
        store_open(now);
    if (!g.log.is_open) {
        g.store_fail++;
        return;
    }

    r = storelog_append(&g.log, buf, len);
    if (r < 0) {
        g.store_fail++;
        if (limit(&g.lim_store, now))
            logmsg(SD_ERR, "storage log append: %s (%llu records lost so far)%s",
                   strerror(-r), (unsigned long long)g.store_fail,
                   g.log.failed ? "; reopening" : "");
        if (g.log.failed) {
            store_close();
            g.next_open = now;
        }
    }
}

/* ===================================================================== */
/* EQ coefficient block (ARCHIVE.md/ProposedStructure.md §3): we are its producer   */
/* ===================================================================== */

static void coeff_detach(void) {
    int r;

    if (!g.cseg.base)
        return;
    r = shm_seg_close(&g.cseg);
    if (r < 0)
        logmsg(SD_ERR, "shm close %s: %s", SHM_COEFF_NAME, strerror(-r));
    memset(&g.cseg, 0, sizeof(g.cseg));
    g.c_attached = 0;
}

/* g.bypass is kept: a reattach only resets anything if bypass then reads
 * differently. */
static void status_detach(void) {
    int r;

    g.s_attached = 0;
    g.have_status = 0;
    if (!g.sseg.base)
        return;
    r = shm_seg_close(&g.sseg);
    if (r < 0)
        logmsg(SD_ERR, "shm close %s: %s", SHM_STATUS_NAME, strerror(-r));
    memset(&g.sseg, 0, sizeof(g.sseg));
}

/* A new audiod starts on a flat EQ and waits for our republish (§5): the
 * Source copy goes flat with it, and the coeff and status blocks are
 * attached again. */
static void audiod_new(void) {
    coeff_detach();
    status_detach();
    eq_flat(&g.eq_cur);
    eq_reset(&g.eqs);
}

/* Returns 0 (attached, or retrying later) or an exit code. On attach, the
 * current gains are queued for republishing. */
static int coeff_attach(uint64_t now) {
    int r;

    if (now < g.next_c_attach)
        return 0;
    g.next_c_attach = now + AZ_ATTACH_NS;

    r = shm_seg_attach(&g.cseg, SHM_COEFF_NAME, tbuf_bytes(sizeof(struct eq_coefs)), 1);
    if (r == -EACCES || r == -EPERM) {
        logmsg(SD_ERR, "coeff block %s: %s (not running as the segment's owner, or "
               "a foreign segment; F9)", SHM_COEFF_NAME, strerror(-r));
        return ANALYZERD_EXIT_SHM_PERM;
    }
    if (r == -ENOENT || r == -EPROTO) {
        memset(&g.cseg, 0, sizeof(g.cseg));
        if (limit(&g.lim_eq, now))
            logmsg(SD_INFO, "waiting for audiod: coeff block %s (%s)", SHM_COEFF_NAME,
                   strerror(-r));
        return 0;
    }
    if (r < 0) {
        memset(&g.cseg, 0, sizeof(g.cseg));
        logmsg(SD_ERR, "coeff block %s: attach: %s", SHM_COEFF_NAME, strerror(-r));
        return ANALYZERD_EXIT_INTERNAL;
    }

    r = tbuf_producer_attach(&g.prod, g.cseg.base, sizeof(struct eq_coefs));
    if (r == -EPROTO || r == -EAGAIN) {
        /* Header not initialised yet, or audiod mid-swap: try again soon. */
        coeff_detach();
        if (r == -EAGAIN)
            g.next_c_attach = now;
        return 0;
    }
    if (r < 0) {
        logmsg(SD_ERR, "coeff block producer attach: %s", strerror(-r));
        coeff_detach();
        return ANALYZERD_EXIT_INTERNAL;
    }
    g.c_attached = 1;
    g.need_publish = 1;
    logmsg(SD_INFO, "attached to coeff block %s (gen %u)", SHM_COEFF_NAME, g.prod.gen);
    return 0;
}

/* Designs db, publishes it, and moves the Source copy onto it. Returns 0,
 * or -errno with the published state unchanged. */
static int publish(const double db[EQ_BANDS], uint64_t now) {
    struct eq_coefs c;
    int r = eqd_solve(&g.eqd, db, &c);

    if (r < 0) {
        /* The solver's caps keep every target solvable: a bug if seen. */
        if (limit(&g.lim_eq, now))
            logmsg(SD_ERR, "EQ design refused the band gains: %s", strerror(-r));
        return r;
    }
    memcpy(tbuf_producer_slot(&g.prod), &c, sizeof c);
    r = tbuf_publish(&g.prod);
    if (r == -ESTALE) {
        logmsg(SD_INFO, "coeff block re-initialised (audiod restarted): reattaching");
        peer_restarted(now);
        audiod_new();
        g.next_c_attach = now;
        return r;
    }
    if (r < 0) {
        if (limit(&g.lim_eq, now))
            logmsg(SD_ERR, "coeff publish: %s", strerror(-r));
        return r;
    }
    g.eq_cur = c;
    memcpy(g.eq_db, db, sizeof g.eq_db);
    g.need_publish = 0;
    g.publishes++;
    g.next_publish = now + AZ_PUBLISH_NS;
    return 0;
}

/* Runs the Source half of g.hop through the EQ audiod applies. */
static void eq_source(void) {
    int bad = 0;

    for (size_t i = 0; i < AZ_HOP; i++)
        g.src_eq[i] = (double)g.hop[2u * i];
    eq_process(&g.eq_cur, &g.eqs, g.src_eq, AZ_HOP);
    for (size_t i = 0; i < AZ_HOP; i++) {
        if (!isfinite(g.src_eq[i]))
            bad = 1;
        g.hop[2u * i] = (float)g.src_eq[i];
    }
    if (bad)
        eq_reset(&g.eqs); /* a NaN in y1/y2 would recirculate */
}

/* At most once a second, once H(f) is trusted: one solver step. Frozen
 * while audiod bypasses the EQ, and while we can't read whether it does. */
static void solve(uint64_t now, const struct xfer_est *xe) {
    double next[EQ_BANDS];

    if (!g.c_attached || g.need_publish || now < g.next_publish)
        return;
    if (!g.have_status || g.bypass)
        return;
    g.eq_result = eqs_step(xe, g.h_updates, mic_curve_db, g.eq_db, next);
    if (g.eq_result == EQS_MOVED && publish(next, now) == 0)
        g.eq_dirty = 1;
}

/* Saves eq_db for the next start (eqstore.h). Never fatal: on failure the
 * gains stay dirty and the next interval tries again. */
static void eq_save(uint64_t now) {
    int r = eqstore_save(g.dir, g.eq_db);

    g.next_save = now + AZ_SAVE_NS;
    if (r == 0) {
        g.eq_dirty = 0;
        return;
    }
    g.save_fail++;
    if (limit(&g.lim_save, now))
        logmsg(SD_ERR, "EQ gains save %s/%s: %s (%llu failed so far; retrying every "
               "%llu s)", g.dir, EQSTORE_NAME, strerror(-r),
               (unsigned long long)g.save_fail,
               (unsigned long long)(AZ_SAVE_NS / NS_PER_S));
}

/* At startup: the saved gains become eq_db, which coeff_attach's republish
 * then sends to audiod. They must also pass eqd_solve: publish() keeps
 * need_publish set on a design failure, which would block solve() for
 * good. Anything wrong means flat, never an exit. */
static void eq_restore(void) {
    double db[EQ_BANDS];
    struct eq_coefs c;
    int r = eqstore_load(g.dir, db);

    if (r == -ENOENT) {
        logmsg(SD_INFO, "no saved EQ gains in %s: starting flat", g.dir);
        return;
    }
    if (r < 0) {
        logmsg(SD_WARNING, "saved EQ gains %s/%s: %s: starting flat", g.dir,
               EQSTORE_NAME, r == -EINVAL ? "invalid file" : strerror(-r));
        return;
    }
    r = eqd_solve(&g.eqd, db, &c);
    if (r < 0) {
        logmsg(SD_WARNING, "saved EQ gains %s/%s: EQ design refused them (%s): "
               "starting flat", g.dir, EQSTORE_NAME, strerror(-r));
        return;
    }
    memcpy(g.eq_db, db, sizeof g.eq_db);
    logmsg(SD_INFO, "EQ gains restored from %s/%s", g.dir, EQSTORE_NAME);
}

/* ===================================================================== */
/* Ring                                                                  */
/* ===================================================================== */

static void detach(void) {
    int r = shm_seg_close(&g.seg);

    if (r < 0)
        logmsg(SD_ERR, "shm close %s: %s", SHM_RING_NAME, strerror(-r));
    memset(&g.seg, 0, sizeof(g.seg));
    g.attached = 0;
    coeff_detach(); /* a replaced ring means replaced coeff and status blocks */
    status_detach();
}

/* Drops H(f) and its alignment: a new audiod may mean a new output
 * latency, so the delay is found again before H(f) restarts. */
static void reset_transfer(void) {
    xfer_reset(&g.xf);
    g.have_h = 0;
    g.h_delay = -1;
    g.h_updates = 0;
    g.eq_result = EQS_WARMING_UP;
}

static void attach_wait(int err, const char *why) {
    if (err != g.attach_err) {
        logmsg(SD_INFO, "waiting for audiod: ring %s (%s)", why, strerror(-err));
        notify("STATUS=waiting for audiod");
    }
    g.attach_err = err;
}

/* Returns 0 (attached, or retrying later) or an exit code. */
static int try_attach(uint64_t now) {
    int r;

    if (now < g.next_attach)
        return 0;
    g.next_attach = now + AZ_ATTACH_NS;

    r = shm_seg_attach(&g.seg, SHM_RING_NAME,
                       ring_bytes(SHM_RING_CAP_FRAMES, SHM_RING_FRAME_SIZE), 0);
    if (r == -EACCES || r == -EPERM) {
        logmsg(SD_ERR, "ring %s: %s (not running as the segment's owner, or a "
               "foreign segment; F9)", SHM_RING_NAME, strerror(-r));
        return ANALYZERD_EXIT_SHM_PERM;
    }
    if (r == -ENOENT || r == -EPROTO) {
        attach_wait(r, r == -ENOENT ? "absent" : "wrong size");
        return 0;
    }
    if (r < 0) {
        logmsg(SD_ERR, "ring %s: attach: %s", SHM_RING_NAME, strerror(-r));
        return ANALYZERD_EXIT_INTERNAL;
    }

    r = ring_reader_attach(&g.rd, g.seg.base, SHM_RING_CAP_FRAMES, SHM_RING_FRAME_SIZE);
    if (r == -EPROTO) {
        /* audiod hasn't initialised the header yet. */
        detach();
        attach_wait(r, "header not ready");
        return 0;
    }
    if (r < 0) {
        logmsg(SD_ERR, "ring reader attach: %s", strerror(-r));
        detach();
        return ANALYZERD_EXIT_INTERNAL;
    }

    g.attached = 1;
    g.attach_err = 0;
    g.dropped_seen = 0;
    g.fill = 0;
    g.last_data = now;
    g.next_replaced = now;
    gcc_reset(&g.gcc); /* a new segment means a new audiod */
    g.have_last = 0;
    reset_transfer();
    audiod_new();
    logmsg(SD_INFO, "attached to ring %s (gen %u)", SHM_RING_NAME, g.rd.gen);
    notify("STATUS=analysing");
    return 0;
}

static void reset_window(void) {
    g.fill = 0;
    eq_reset(&g.eqs); /* the Source stream is discontinuous */
    summary_add_reset(&g.sum);
}

/* ===================================================================== */
/* Status block (status.h): we read bypass only                          */
/* ===================================================================== */

/* Returns 0 (attached, or retrying later) or an exit code. */
static int status_attach(uint64_t now) {
    int r;

    if (now < g.next_s_attach)
        return 0;
    g.next_s_attach = now + AZ_ATTACH_NS;

    r = shm_seg_attach(&g.sseg, SHM_STATUS_NAME,
                       seqlock_bytes(sizeof(struct status_block)), 0);
    if (r == -EACCES || r == -EPERM) {
        logmsg(SD_ERR, "status block %s: %s (not running as the segment's owner, or "
               "a foreign segment; F9)", SHM_STATUS_NAME, strerror(-r));
        return ANALYZERD_EXIT_SHM_PERM;
    }
    if (r == -ENOENT || r == -EPROTO) {
        memset(&g.sseg, 0, sizeof(g.sseg));
        if (limit(&g.lim_status, now))
            logmsg(SD_INFO, "waiting for audiod: status block %s (%s)", SHM_STATUS_NAME,
                   strerror(-r));
        return 0;
    }
    if (r < 0) {
        memset(&g.sseg, 0, sizeof(g.sseg));
        logmsg(SD_ERR, "status block %s: attach: %s", SHM_STATUS_NAME, strerror(-r));
        return ANALYZERD_EXIT_INTERNAL;
    }

    r = seqlock_reader_attach(&g.srd, g.sseg.base, sizeof(struct status_block));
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
        return ANALYZERD_EXIT_INTERNAL;
    }
    g.s_attached = 1;
    logmsg(SD_INFO, "attached to status block %s (gen %u)", SHM_STATUS_NAME, g.srd.gen);
    return 0;
}

/* audiod now plays Source with the EQ, or around it, where it didn't. The
 * window and H(f) hold the other state, and so may the next hop or so in
 * the ring: drop them all. */
static void bypass_changed(void) {
    reset_window();
    reset_transfer();
    g.settle = AZ_BYPASS_SETTLE_HOPS;
    logmsg(SD_INFO, "audiod EQ bypass %s: window and transfer function reset, "
           "EQ solver %s", g.bypass ? "on" : "off",
           g.bypass ? "frozen" : "resumes after its warm-up");
}

static void poll_status(uint64_t now) {
    struct status_block st;
    enum peer_event ev;
    uint64_t age;
    int r = seqlock_read(&g.srd, &st);

    if (r == -ESTALE) {
        /* audiod restarted in place: read again under the new gen. */
        peer_restarted(now);
        status_detach();
        g.next_s_attach = now;
        return;
    }
    if (r != 0) {
        /* -EAGAIN: a write overlapped every try; keep the last value. A
         * writer killed mid-write leaves it so for good: no progress. */
        if (g.have_status) {
            ev = peerwatch_update(&g.pw, g.last_hb, now, &age); /* age set here first */
            peer_log(ev, age, NULL);
        }
        return;
    }
    g.have_status = 1;
    g.last_hb = st.heartbeat;
    ev = peerwatch_update(&g.pw, st.heartbeat, now, &age);
    peer_log(ev, age, NULL);
    if ((st.bypass != 0) != g.bypass) {
        g.bypass = st.bypass != 0;
        bypass_changed();
    }
}

/* Updates H(f) from System over the newest AZ_N frames and Source g.h_delay
 * frames earlier, once this hop's delay estimate is trusted. The alignment
 * is held between resets: changing it under the smoothed cross spectrum
 * would rotate the phase of new windows against old ones (60° at 8 kHz
 * for 2 frames) and cancel part of |H|. */
static void transfer(uint64_t now, const struct gcc_est *est) {
    struct xfer_est xe;
    size_t start;
    long d;
    int r;

    if (est->peak < AZ_PEAK_MIN)
        return;
    d = lround(est->delay_frames);
    if (d < 0)
        d = 0; /* -0.5 frames rounds away from zero */

    if (g.h_delay < 0) {
        g.h_delay = d;
    } else if (fabs(est->delay_frames - (double)g.h_delay) > AZ_REALIGN) {
        if (limit(&g.lim_align, now))
            logmsg(SD_INFO, "delay moved %.2f -> %.2f ms: transfer estimate reset",
                   (double)g.h_delay * 1000.0 / AZ_RATE,
                   est->delay_frames * 1000.0 / AZ_RATE);
        reset_transfer();
        g.h_delay = d;
        summary_add_reset(&g.sum);
    }
    if (g.fill < AZ_N + (size_t)g.h_delay)
        return;

    start = g.fill - AZ_N;
    r = xfer_update(&g.xf, g.win + 2u * (start - (size_t)g.h_delay),
                    g.win + 2u * start + 1u, 2u, &xe);
    if (r == -ERANGE) {
        summary_add_reset(&g.sum);
        g.have_h = 0;
        g.h_updates = 0; /* xfer_update reset its state */
        if (limit(&g.lim_est, now))
            logmsg(SD_WARNING, "non-finite transfer state: estimate reset");
        return;
    }
    g.hlast = xe;
    g.have_h = 1;
    g.h_updates++;
    summary_add_coherence(&g.sum, xe.coherence);
    solve(now, &xe);
}

/* One hop has been read into g.hop. */
static void on_hop(uint64_t now) {
    struct gcc_est est;
    double src_rms;
    int r;

    summary_add_levels(&g.sum, g.hop, AZ_HOP, &src_rms);
    if (g.settle > 0) {
        g.settle--;
        return;
    }
    /* Levels and the gate use raw Source; GCC-PHAT and H(f) see it as
     * audiod sent it: through the EQ, or around it in bypass. */
    if (!g.bypass)
        eq_source();

    if (g.fill == AZ_HIST) {
        memmove(g.win, g.win + 2u * AZ_HOP,
                (size_t)(AZ_HIST - AZ_HOP) * 2u * sizeof(float));
        g.fill -= AZ_HOP;
    }
    memcpy(g.win + 2u * g.fill, g.hop, (size_t)AZ_HOP * 2u * sizeof(float));
    g.fill += AZ_HOP;

    if (g.fill < AZ_N || src_rms < AZ_SRC_GATE)
        return;

    /* GCC-PHAT compares both channels over the same, newest AZ_N frames:
     * the lag it finds is what aligns them. */
    r = gcc_update(&g.gcc, g.win + 2u * (g.fill - AZ_N), &est);
    if (r == -ERANGE) {
        summary_add_reset(&g.sum);
        g.have_last = 0;
        if (limit(&g.lim_est, now))
            logmsg(SD_WARNING, "non-finite analysis state: estimator reset");
        return;
    }
    summary_add_estimate(&g.sum, &est);
    g.last = est;
    g.have_last = 1;
    transfer(now, &est);
}

/* Reads up to AZ_HOPS_PER_TICK hops. Returns 0 or an exit code. */
static int drain(uint64_t now) {
    for (unsigned i = 0; i < AZ_HOPS_PER_TICK; i++) {
        int r = ring_read(&g.rd, g.hop, AZ_HOP);

        switch (r) {
        case 0:
            g.last_data = now;
            g.hops++;
            on_hop(now);
            break;

        case -EAGAIN:
            /* A replaced segment shows no gen change on the old mapping. */
            if (now - g.last_data > AZ_IDLE_NS && now >= g.next_replaced) {
                g.next_replaced = now + AZ_ATTACH_NS;
                r = shm_seg_replaced(&g.seg);
                if (r == 1) {
                    logmsg(SD_INFO, "ring %s replaced: reattaching", SHM_RING_NAME);
                    g.audiod_restarts++;
                    peer_restarted(now);
                    detach();
                    g.next_attach = now;
                } else if (r < 0 && limit(&g.lim_misc, now)) {
                    logmsg(SD_ERR, "ring %s: replaced check: %s", SHM_RING_NAME,
                           strerror(-r));
                }
            }
            return 0;

        case -EPIPE: {
            uint64_t lost = g.rd.dropped - g.dropped_seen;

            g.dropped_seen = g.rd.dropped;
            g.frames_dropped += lost;
            summary_add_drop(&g.sum, lost);
            reset_window();
            if (limit(&g.lim_ring, now))
                logmsg(SD_WARNING, "fell behind the ring: %llu frames dropped "
                       "(%llu total), window reset", (unsigned long long)lost,
                       (unsigned long long)g.rd.dropped);
            break;
        }

        case -ESTALE:
            g.audiod_restarts++;
            peer_restarted(now);
            reset_window();
            gcc_reset(&g.gcc); /* the output latency may have changed */
            g.have_last = 0;
            reset_transfer();
            audiod_new();
            logmsg(SD_INFO, "audiod restarted (ring gen %u): window, "
                   "estimator and transfer function reset, EQ to republish", g.rd.gen);
            break;

        default:
            logmsg(SD_ERR, "ring_read: %s", strerror(-r));
            return ANALYZERD_EXIT_INTERNAL;
        }
    }
    return 0;
}

/* ===================================================================== */
/* Main loop                                                             */
/* ===================================================================== */

/* Appends to buf at *len; output past size is cut off, never overrun. */
__attribute__((format(printf, 4, 5)))
static void append(char *buf, size_t size, size_t *len, const char *fmt, ...) {
    va_list ap;
    int r;

    if (*len >= size)
        return;
    va_start(ap, fmt);
    r = vsnprintf(buf + *len, size - *len, fmt, ap);
    va_end(ap);
    if (r < 0)
        return;
    *len += (size_t)r;
    if (*len > size)
        *len = size;
}

/* Delay, aligned coherence and the 19 band gains. The gains are shown
 * relative to the coherence-weighted mean of the trusted bands: the
 * absolute level holds the mic preamp gain, so only the shape means
 * anything. Display only; the EQ solver does its own normalisation. Then
 * the solver's state and the applied EQ gains. */
static void status_line(void) {
    char buf[768];
    size_t len = 0;
    double w = 0.0, m = 0.0;

    if (!g.attached)
        return;
    if (!g.have_last) {
        notify("STATUS=analysing: no estimate yet (Source below gate?)");
        return;
    }
    append(buf, sizeof buf, &len, "STATUS=analysing: delay %.2f ms",
           g.last.delay_frames * 1000.0 / AZ_RATE);
    if (!g.have_h) {
        append(buf, sizeof buf, &len, ", transfer: waiting for a trusted delay");
        notify(buf);
        return;
    }

    for (size_t b = 0; b < XFER_BANDS; b++) {
        if (g.hlast.coh[b] >= AZ_TRUST_COH) {
            w += g.hlast.coh[b];
            m += g.hlast.coh[b] * g.hlast.gain_db[b];
        }
    }
    append(buf, sizeof buf, &len, ", coherence %.2f, H dB rel (112 Hz-7.2 kHz):",
           g.hlast.coherence);
    for (size_t b = 0; b < XFER_BANDS; b++) {
        if (w > 0.0 && g.hlast.coh[b] >= AZ_TRUST_COH)
            append(buf, sizeof buf, &len, " %+.1f", g.hlast.gain_db[b] - m / w);
        else
            append(buf, sizeof buf, &len, " -");
    }
    if (!g.c_attached) {
        append(buf, sizeof buf, &len, "; EQ: waiting for the coeff block");
    } else {
        append(buf, sizeof buf, &len, "; EQ %s (%llu published), dB:",
               g.bypass ? "frozen (bypass)" : eqs_result_str(g.eq_result),
               (unsigned long long)g.publishes);
        for (size_t b = 0; b < EQ_BANDS; b++)
            append(buf, sizeof buf, &len, " %+.1f", g.eq_db[b]);
    }
    notify(buf);
}

/* The soak's heartbeat line (procstat.h). */
static void heartbeat_log(uint64_t now) {
    char res[64];
    int rss_err, fds_err;

    procstat_fmt(res, sizeof res, &rss_err, &fds_err);
    if (rss_err)
        logmsg(SD_ERR, "heartbeat: /proc/self/statm: %s", strerror(-rss_err));
    if (fds_err)
        logmsg(SD_ERR, "heartbeat: /proc/self/fd: %s", strerror(-fds_err));
    logmsg(SD_INFO, "heartbeat uptime=%llus %s hops=%llu frames_dropped=%llu "
           "audiod_downs=%llu audiod_restarts=%llu published=%llu store_fail=%llu "
           "save_fail=%llu", (unsigned long long)((now - g.start_ns) / NS_PER_S), res,
           (unsigned long long)g.hops, (unsigned long long)g.frames_dropped,
           (unsigned long long)g.audiod_downs, (unsigned long long)g.audiod_restarts,
           (unsigned long long)g.publishes, (unsigned long long)g.store_fail,
           (unsigned long long)g.save_fail);
}

static int run(void) {
    struct timespec tick = { .tv_sec = 0, .tv_nsec = AZ_TICK_NS };
    sigset_t sigs;
    uint64_t now = now_ns();
    uint64_t next_record = now + AZ_RECORD_NS, next_wd = now;
    uint64_t next_hb = g.start_ns + HEARTBEAT_FIRST_NS;
    int r;

    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);

    for (;;) {
        r = sigtimedwait(&sigs, NULL, &tick);
        if (r == SIGTERM || r == SIGINT) {
            logmsg(SD_INFO, "%s: stopping", strsignal(r));
            if (g.eq_dirty)
                eq_save(now_ns());
            return ANALYZERD_EXIT_OK;
        }
        if (r < 0 && errno != EAGAIN && errno != EINTR) {
            logmsg(SD_ERR, "sigtimedwait: %s", strerror(errno));
            return ANALYZERD_EXIT_INTERNAL;
        }

        now = now_ns();
        if (!g.attached && (r = try_attach(now)) != 0)
            return r;
        if (g.attached && !g.c_attached && (r = coeff_attach(now)) != 0)
            return r;
        if (g.c_attached && g.need_publish)
            publish(g.eq_db, now);
        if (g.attached && !g.s_attached && (r = status_attach(now)) != 0)
            return r;
        if (g.s_attached)
            poll_status(now);
        if (g.attached && (r = drain(now)) != 0)
            return r;

        now = now_ns();
        if (now >= next_record) {
            store_record(now);
            next_record += AZ_RECORD_NS;
            if (next_record <= now) /* after a stall, don't burst */
                next_record = now + AZ_RECORD_NS;
        }
        if (g.eq_dirty && now >= g.next_save)
            eq_save(now);
        if (now >= next_wd) {
            notify("WATCHDOG=1");
            status_line();
            next_wd = now + AZ_WD_NS;
        }
        if (now >= next_hb) {
            heartbeat_log(now);
            next_hb = now + HEARTBEAT_EVERY_NS;
        }
    }
}

static void usage(const char *argv0) {
    fprintf(stderr, "usage: %s [--log-dir DIR]\n"
            "  DIR defaults to $STATE_DIRECTORY (systemd StateDirectory=)\n", argv0);
}

/* First ':'-separated entry of $STATE_DIRECTORY, or NULL. */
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
        { "log-dir", required_argument, NULL, 'l' },
        { NULL, 0, NULL, 0 },
    };
    struct timespec ts;
    sigset_t sigs;
    int c, r, rc = ANALYZERD_EXIT_INTERNAL;

    while ((c = getopt_long(argc, argv, "l:", opts, NULL)) != -1) {
        if (c == 'l' && optarg[0] != '\0') {
            g.dir = optarg;
        } else {
            usage(argv[0]);
            return ANALYZERD_EXIT_INTERNAL;
        }
    }
    if (optind != argc) {
        usage(argv[0]);
        return ANALYZERD_EXIT_INTERNAL;
    }
    if (!g.dir)
        g.dir = state_dir();
    if (!g.dir) {
        logmsg(SD_ERR, "no log directory: pass --log-dir or set StateDirectory=");
        usage(argv[0]);
        return ANALYZERD_EXIT_INTERNAL;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        logmsg(SD_ERR, "CLOCK_MONOTONIC: %s", strerror(errno));
        return ANALYZERD_EXIT_INTERNAL;
    }
    g.start_ns = (uint64_t)ts.tv_sec * NS_PER_S + (uint64_t)ts.tv_nsec;
    peerwatch_init(&g.pw);

    /* Taken only by sigtimedwait in run(). */
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);
    r = sigprocmask(SIG_BLOCK, &sigs, NULL);
    if (r != 0) {
        logmsg(SD_ERR, "sigprocmask: %s", strerror(errno));
        return ANALYZERD_EXIT_INTERNAL;
    }

    g.h_delay = -1;
    g.win = malloc((size_t)AZ_HIST * 2u * sizeof(float));
    g.hop = malloc((size_t)AZ_HOP * 2u * sizeof(float));
    g.src_eq = malloc((size_t)AZ_HOP * sizeof(double));
    if (!g.win || !g.hop || !g.src_eq) {
        logmsg(SD_ERR, "analysis buffers: %s", strerror(ENOMEM));
        goto cleanup;
    }
    r = gcc_init(&g.gcc, AZ_N, AZ_MAX_LAG, AZ_ALPHA, AZ_RATE,
                 AZ_BAND_LO_HZ, AZ_BAND_HI_HZ);
    if (r < 0) {
        logmsg(SD_ERR, "gcc_init: %s", strerror(-r));
        goto cleanup;
    }
    r = xfer_init(&g.xf, AZ_N, AZ_H_ALPHA, AZ_RATE);
    if (r < 0) {
        logmsg(SD_ERR, "xfer_init: %s", strerror(-r));
        goto cleanup;
    }
    r = eqd_init(&g.eqd, AZ_RATE);
    if (r < 0) {
        logmsg(SD_ERR, "eqd_init: %s", strerror(-r));
        goto cleanup;
    }
    eq_flat(&g.eq_cur);
    g.eq_result = EQS_WARMING_UP;
    logmsg(SD_INFO, "mic curve: %s", mic_curve_model);
    eq_restore();

    /* First open now, so a restart logs its recovery right away. */
    store_open(now_ns());
    notify("READY=1\nSTATUS=waiting for audiod");

    rc = run();

cleanup:
    store_close();
    if (g.attached)
        detach();
    coeff_detach();
    status_detach();
    gcc_free(&g.gcc);
    xfer_free(&g.xf);
    free(g.win);
    free(g.hop);
    free(g.src_eq);
    return rc;
}
