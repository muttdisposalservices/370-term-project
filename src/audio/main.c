/* audiod: the UMC202HD I/O daemon (ProposedStructure.md §1-§5, plan.md).
 *
 * Glue only: every algorithm lives in a tested src/common/ module. This
 * file owns ALSA, the two threads, the shm segments and sd_notify.
 *
 * Threads:
 *   - RT thread: pins itself to core 3 at SCHED_FIFO 80 (C5), locks both
 *     PCMs (C4) and runs the time-gated period loop (C1, F1). It never logs,
 *     allocates or exits; a fatal condition is stored in g_rt_exit and the
 *     thread returns.
 *   - main thread: startup, then the watchdog loop (C14, F2): stall check,
 *     READY=1 / WATCHDOG=1, signals, and all logging.
 *
 * Exit codes are plan.md F10 (audiod_exit.h). */
#define _GNU_SOURCE

#include <errno.h>
#include <getopt.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <alsa/asoundlib.h>
#include <systemd/sd-daemon.h>

#include "audiod_exit.h"
#include "biquad.h"
#include "limiter.h"
#include "mutegate.h"
#include "pace.h"
#include "param.h"
#include "pcmfmt.h"
#include "procstat.h"
#include "ring.h"
#include "seqlock.h"
#include "shm.h"
#include "stall.h"
#include "status.h"
#include "tbuf.h"

#define AUDIOD_RATE        96000u
#define AUDIOD_CHANNELS    2u
#define AUDIOD_PERIODS     2u     /* buffer = 2 periods (C15) */
#define AUDIOD_MAX_PERIOD  96u    /* 48, else 96 (C2) */
#define AUDIOD_RT_CPU      3      /* C5 */
#define AUDIOD_RT_PRIO     80     /* C5 */
#define AUDIOD_STALL_PERIODS 8    /* DIAGNOSTIC (Aaron, 2026-12-09), not yet Hazel-
                                     reviewed: wait_capture()/wait_playback()'s
                                     deadline, in periods, instead of 1. See the
                                     comment at wait_capture() and
                                     discrepancies/BringUpNeeds.md section 7 --
                                     testing whether a longer but still-bounded
                                     deadline keeps the 2026-12-05 hang fix
                                     (exit 12) while not misclassifying normal
                                     jitter as a stall the way 1 period did. */
#define AUDIOD_RT_STACK    (256u * 1024u)
#define AUDIOD_PREFAULT    (64u * 1024u)
#define AUDIOD_SHM_MODE    0600   /* F9 */
#define WD_TICK_NS         5000000L    /* watchdog thread wake interval */
#define WD_NOTIFY_NS       5000000000ull /* WATCHDOG=1 every 5 s (C14) */
#define NS_PER_S           1000000000ull

#define RT_RUNNING (-1)

/* ---- state shared between threads (atomics only) ---- */
static atomic_int g_stop;                   /* main -> RT: drain and stop */
static atomic_int g_locked_once;            /* RT -> main: send READY=1 */
static atomic_int g_rt_exit = RT_RUNNING;   /* RT -> main: exit code */
static atomic_int g_rt_err;                 /* RT -> main: errno behind it */

static uint64_t g_start_ns; /* set by main before any thread; read-only after */

/* ---- set up by main before the RT thread starts, then RT-owned ---- */
static snd_pcm_t *g_cap, *g_pb;
static enum pcm_fmt g_fmt_cap, g_fmt_pb;
static snd_pcm_uframes_t g_period;

static struct ring_writer g_ring;
static struct seqlock_writer g_status_w;
static struct tbuf_consumer g_coeff_c, g_param_c;

static struct status_block g_st;
static struct status_meter g_meter;
static struct pace g_pace;
static struct mute_gate g_gate;
static struct limiter g_lim;
static struct eq_coefs g_eq_cur, g_eq_next;
static struct eq_state g_eqs;
static int g_eq_staged;
static int g_bypass;

/* 4-byte samples at most (S32_LE, S24_LE). */
static unsigned char g_raw_in[AUDIOD_MAX_PERIOD * AUDIOD_CHANNELS * 4];
static unsigned char g_raw_out[AUDIOD_MAX_PERIOD * AUDIOD_CHANNELS * 4];
static double g_source[AUDIOD_MAX_PERIOD];
static float g_ringf[AUDIOD_MAX_PERIOD * AUDIOD_CHANNELS];

__attribute__((format(printf, 2, 3)))
static void logmsg(const char *lvl, const char *fmt, ...) {
    va_list ap;

    fputs(lvl, stderr);
    fputs("audiod: ", stderr);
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

/* ===================================================================== */
/* RT thread                                                             */
/* ===================================================================== */

/* Advances the heartbeat and publishes the status block. Called once per
 * period and between the steps of lock(), so the stall watchdog sees
 * progress through a relock (C14). */
static void publish_status(void) {
    g_st.heartbeat++;
    g_st.mute_state = (uint32_t)g_gate.state;
    g_st.mute_reason = mute_gate_reason(&g_gate);
    seqlock_write(&g_status_w, &g_st);
}

/* The single start/relock sequence (C4, C14): prepare both, pre-fill
 * playback with silence, start capture, then playback (H3: no settle wait
 * needed). Returns 0 or a negative ALSA error. */
static int lock_streams(int first) {
    int r;

    if (!first) {
        r = snd_pcm_drop(g_cap);
        if (r < 0)
            return r;
        r = snd_pcm_drop(g_pb);
        if (r < 0)
            return r;
    }
    publish_status();

    r = snd_pcm_prepare(g_cap);
    if (r < 0)
        return r;
    r = snd_pcm_prepare(g_pb);
    if (r < 0)
        return r;

    /* start_threshold is the boundary, so this doesn't start playback. */
    memset(g_raw_out, 0, sizeof g_raw_out);
    for (unsigned i = 0; i < AUDIOD_PERIODS; i++) {
        snd_pcm_sframes_t w = snd_pcm_mmap_writei(g_pb, g_raw_out, g_period);
        if (w < 0)
            return (int)w;
        if ((snd_pcm_uframes_t)w != g_period)
            return -EIO;
    }
    publish_status();

    r = snd_pcm_start(g_cap);
    if (r < 0)
        return r;
    uint64_t t0 = now_ns();
    r = snd_pcm_start(g_pb);
    if (r < 0)
        return r;

    r = pace_init(&g_pace, AUDIOD_RATE, (uint32_t)g_period, t0);
    if (r < 0)
        return r;
    eq_reset(&g_eqs);
    mute_gate_locked(&g_gate);
    publish_status();
    return 0;
}

/* Maps an ALSA error from the loop to an action: 0 = xrun (relock),
 * otherwise the F10 exit code. */
static int classify(int err) {
    if (err == -EPIPE || err == -ESTRPIPE)
        return 0;
    if (err == -ENODEV)
        return AUDIOD_EXIT_DEVICE_LOST;
    return AUDIOD_EXIT_INTERNAL;
}

/* Up to AUDIOD_RELOCK_MAX attempts in a row. Returns 0 once locked, or the
 * F10 exit code (err gets the last ALSA error). */
static int relock(int first, int *err) {
    for (int tries = 0; tries < AUDIOD_RELOCK_MAX; tries++) {
        mute_gate_unlocked(&g_gate);
        int r = lock_streams(first && tries == 0);
        if (r == 0)
            return 0;
        *err = r;
        if (r == -ENODEV)
            return AUDIOD_EXIT_DEVICE_LOST;
        publish_status();
    }
    return AUDIOD_EXIT_RELOCK;
}

/* Waits up to one period for playback room. The USB hw pointer moves in
 * chunks, so it can trail capture briefly; longer than a period means the
 * streams have slipped, which is handled as an xrun (C4). */
/* DIAGNOSTIC (Aaron, 2026-12-09): deadline widened from 1 period to
 * AUDIOD_STALL_PERIODS -- see that define and BringUpNeeds.md section 7.
 * To revert: change back to `now_ns() + g_pace.period_ns`. */
static int wait_playback(snd_pcm_uframes_t n) {
    uint64_t deadline = now_ns() + AUDIOD_STALL_PERIODS * g_pace.period_ns;

    for (;;) {
        snd_pcm_sframes_t a = snd_pcm_avail_update(g_pb);
        if (a < 0)
            return (int)a;
        if ((snd_pcm_uframes_t)a >= n)
            return 0;
        if (now_ns() >= deadline)
            return -EPIPE;
    }
}

/* SUGGESTED FIX (Aaron, 2026-12-05) -- audiod is Hazel's file; this is a
 * proposal for her review, not a unilateral change. Not yet verified on
 * hardware against a reproduced stall -- see discrepancies/resolved_issues.md
 * ("audiod exit 12 (stop-drain stall)") for the evidence this responds to.
 *
 * Why: the capture-ready wait inlined in run_period() (just below) had no
 * deadline, unlike wait_playback() right above it. If snd_pcm_avail_update()
 * ever kept returning a non-negative value under n (observed stall: RT
 * thread parked in snd_pcm_ioctl, heartbeat frozen, exit 12 ~100ms later),
 * the RT thread spun forever instead of treating it as a recoverable xrun.
 * This mirrors wait_playback()'s existing one-period deadline so a timeout
 * becomes an ordinary -EPIPE into classify()/relock(), not a hang. */
/* DIAGNOSTIC (Aaron, 2026-12-09): deadline widened from 1 period to
 * AUDIOD_STALL_PERIODS, same reasoning as wait_playback() above -- see that
 * define and BringUpNeeds.md section 7. The previous diagnostic swap (fully
 * unbounded spin, tested first to confirm the one-period deadline was the
 * cause at all) is reverted; this replaces it as the real candidate fix. */
static int wait_capture(snd_pcm_uframes_t n, snd_pcm_sframes_t *out) {
    uint64_t deadline = now_ns() + AUDIOD_STALL_PERIODS * g_pace.period_ns;

    for (;;) {
        snd_pcm_sframes_t a = snd_pcm_avail_update(g_cap);
        if (a < 0)
            return (int)a;
        if ((snd_pcm_uframes_t)a >= n) {
            *out = a;
            return 0;
        }
        if (now_ns() >= deadline)
            return -EPIPE;
    }
}
/* END SUGGESTED FIX */

/* Applies a fresh ctld param block if it validates (C11). */
static void poll_param(void) {
    struct param_block p;

    if (tbuf_consumer_poll(&g_param_c) != 1)
        return;
    memcpy(&p, tbuf_consumer_slot(&g_param_c), sizeof p);
    if (!param_valid(&p) || limiter_set_ceiling(&g_lim, p.ceiling_dbfs) != 0) {
        g_st.rejected_param++;
        return;
    }
    int bypass = p.bypass != 0;
    if (g_bypass && !bypass)
        eq_reset(&g_eqs); /* stale state from before the bypass */
    g_bypass = bypass;
    g_st.bypass = (uint32_t)bypass;
    mute_gate_params_seen(&g_gate);
}

/* Stages a fresh analyzerd coeff block for a one-period ramp (C11). */
static void poll_coeff(void) {
    if (tbuf_consumer_poll(&g_coeff_c) != 1)
        return;
    memcpy(&g_eq_next, tbuf_consumer_slot(&g_coeff_c), sizeof g_eq_next);
    if (!eq_coefs_valid(&g_eq_next)) {
        g_st.rejected_coeff++;
        return;
    }
    g_eq_staged = 1;
}

/* One period. Returns 0 or a negative ALSA error. */
static int run_period(void) {
    const snd_pcm_uframes_t n = g_period;
    snd_pcm_sframes_t a = 0, rw; /* = 0: wait_capture() always sets it before
                                  * returning 0, but the compiler can't see
                                  * that across the call (SUGGESTED FIX). */
    int r;

    /* F1: spin on the clock, then poll the hw pointer near the boundary. */
    while (now_ns() < pace_poll_from(&g_pace))
        ;
    /* SUGGESTED FIX (Aaron, 2026-12-05): original unbounded spin commented
     * out below, not deleted -- for Hazel's review. See wait_capture()'s
     * comment above for why. To revert: delete the wait_capture() call
     * below and uncomment this block instead.
     *
     * for (;;) {
     *     a = snd_pcm_avail_update(g_cap);
     *     if (a < 0)
     *         return (int)a;
     *     if ((snd_pcm_uframes_t)a >= n)
     *         break;
     * }
     */
    /* DIAGNOSTIC (Aaron, 2026-12-09): back to calling wait_capture() --
     * confirmed (BringUpNeeds.md section 7) that the one-period deadline was
     * the storm's cause by testing the unbounded spin above; now testing
     * wait_capture()'s widened AUDIOD_STALL_PERIODS deadline instead, which
     * keeps bounded hang protection instead of removing it outright. */
    r = wait_capture(n, &a);
    if (r < 0)
        return r;
    /* END SUGGESTED FIX */
    pace_reanchor(&g_pace, now_ns(), (uint64_t)a);

    rw = snd_pcm_mmap_readi(g_cap, g_raw_in, n);
    if (rw < 0)
        return (int)rw;
    if ((snd_pcm_uframes_t)rw != n)
        return -EPIPE;

    /* Raw L/R into the ring first: nothing downstream may affect it. */
    pcm_capture(g_fmt_cap, g_raw_in, n, g_source, g_ringf);
    (void)ring_push(&g_ring, g_ringf, (uint32_t)n); /* n <= cap: can't fail */

    poll_param();
    poll_coeff();

    if (g_bypass) {
        if (g_eq_staged) {
            g_eq_cur = g_eq_next; /* nothing passes the EQ: no ramp needed */
            g_eq_staged = 0;
        }
    } else if (g_eq_staged) {
        eq_process_ramp(&g_eq_cur, &g_eq_next, &g_eqs, g_source, n);
        g_eq_cur = g_eq_next;
        g_eq_staged = 0;
    } else {
        eq_process(&g_eq_cur, &g_eqs, g_source, n);
    }

    double gain = limiter_process(&g_lim, g_source, n);
    if (mute_gate_check(&g_gate, g_source, n))
        eq_reset(&g_eqs); /* a NaN in y1/y2 would recirculate */
    mute_gate_apply(&g_gate, g_source, n);
    if (pcm_playback(g_fmt_pb, g_source, n, g_raw_out) != 0)
        eq_reset(&g_eqs); /* unreachable: the gate already zeroed it */

    r = wait_playback(n);
    if (r < 0)
        return r;
    rw = snd_pcm_mmap_writei(g_pb, g_raw_out, n);
    if (rw < 0)
        return (int)rw;
    if ((snd_pcm_uframes_t)rw != n)
        return -EPIPE;

    status_meter_period(&g_meter, g_ringf, g_source, n, gain, &g_st);
    publish_status();
    return 0;
}

static void rt_finish(int code, int err) {
    atomic_store(&g_rt_err, err);
    atomic_store(&g_rt_exit, code);
}

static void *rt_main(void *arg) {
    (void)arg;
    cpu_set_t cpus;
    struct sched_param sp = { .sched_priority = AUDIOD_RT_PRIO };
    volatile unsigned char prefault[AUDIOD_PREFAULT];
    int r, err = 0, code;

    /* C5: affinity before the priority, so it never runs FIFO elsewhere.
     * Logging is fine here: the loop hasn't started. */
    CPU_ZERO(&cpus);
    CPU_SET(AUDIOD_RT_CPU, &cpus);
    r = pthread_setaffinity_np(pthread_self(), sizeof cpus, &cpus);
    if (r != 0) {
        logmsg(SD_ERR, "RT thread: pin to core %d: %s", AUDIOD_RT_CPU, strerror(r));
        rt_finish(AUDIOD_EXIT_RT_SETUP, -r);
        return NULL;
    }
    r = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (r != 0) {
        logmsg(SD_ERR, "RT thread: SCHED_FIFO %d: %s", AUDIOD_RT_PRIO, strerror(r));
        rt_finish(AUDIOD_EXIT_RT_SETUP, -r);
        return NULL;
    }
    for (size_t i = 0; i < sizeof prefault; i += 4096)
        prefault[i] = 0;

    code = relock(1, &err);
    if (code != 0) {
        rt_finish(code, err);
        return NULL;
    }
    atomic_store(&g_locked_once, 1);

    unsigned drain = 0; /* silent periods still to play before stopping */
    for (;;) {
        if (drain == 0 && atomic_load_explicit(&g_stop, memory_order_relaxed)) {
            mute_gate_unlocked(&g_gate); /* step to exact zeros */
            drain = AUDIOD_PERIODS + 1;
        }
        if (drain != 0 && --drain == 0)
            break;

        r = run_period();
        if (r == 0)
            continue;
        code = classify(r);
        if (code != 0) {
            rt_finish(code, r);
            return NULL;
        }
        g_st.xruns++;
        code = relock(0, &err);
        if (code != 0) {
            rt_finish(code, err);
            return NULL;
        }
    }

    /* §5: the buffer has played out as silence; now stop both streams. */
    r = snd_pcm_drop(g_pb);
    if (r == 0)
        r = snd_pcm_drop(g_cap);
    rt_finish(AUDIOD_EXIT_OK, r);
    return NULL;
}

/* ===================================================================== */
/* main thread: startup                                                  */
/* ===================================================================== */

struct segs {
    struct shm_seg status, ring, coeff, param;
};

static int seg_fail(const char *name, int r) {
    logmsg(SD_ERR, "shm %s: %s", name, strerror(-r));
    return (r == -EACCES || r == -EPERM) ? AUDIOD_EXIT_SHM_PERM : AUDIOD_EXIT_INTERNAL;
}

/* C12: create or repair all four segments and init them under one gen. */
static int setup_shm(struct segs *s) {
    const size_t st_bytes = seqlock_bytes(sizeof(struct status_block));
    const size_t ring_sz = ring_bytes(SHM_RING_CAP_FRAMES, SHM_RING_FRAME_SIZE);
    const size_t coeff_sz = tbuf_bytes(sizeof(struct eq_coefs));
    const size_t param_sz = tbuf_bytes(sizeof(struct param_block));
    struct seqlock_reader peek;
    uint32_t prev = 0;
    int have_prev = 0, r;

    if (!st_bytes || !ring_sz || !coeff_sz || !param_sz) {
        logmsg(SD_ERR, "shm: invalid segment size");
        return AUDIOD_EXIT_INTERNAL;
    }

    r = shm_seg_create(&s->status, SHM_STATUS_NAME, st_bytes, AUDIOD_SHM_MODE);
    if (r < 0)
        return seg_fail(SHM_STATUS_NAME, r);
    if (r == 0 && seqlock_reader_attach(&peek, s->status.base,
                                        sizeof(struct status_block)) == 0) {
        have_prev = 1;
        prev = peek.gen;
    }
    uint32_t gen = shm_next_gen(have_prev, prev, now_ns() ^ (uint64_t)getpid());

    r = shm_seg_create(&s->ring, SHM_RING_NAME, ring_sz, AUDIOD_SHM_MODE);
    if (r < 0)
        return seg_fail(SHM_RING_NAME, r);
    r = shm_seg_create(&s->coeff, SHM_COEFF_NAME, coeff_sz, AUDIOD_SHM_MODE);
    if (r < 0)
        return seg_fail(SHM_COEFF_NAME, r);
    r = shm_seg_create(&s->param, SHM_PARAM_NAME, param_sz, AUDIOD_SHM_MODE);
    if (r < 0)
        return seg_fail(SHM_PARAM_NAME, r);

    r = seqlock_init(s->status.base, sizeof(struct status_block), gen, &g_status_w);
    if (r < 0)
        return seg_fail(SHM_STATUS_NAME, r);
    r = ring_init(s->ring.base, SHM_RING_CAP_FRAMES, SHM_RING_FRAME_SIZE, gen, &g_ring);
    if (r < 0)
        return seg_fail(SHM_RING_NAME, r);
    r = tbuf_init(s->coeff.base, sizeof(struct eq_coefs), gen, &g_coeff_c);
    if (r < 0)
        return seg_fail(SHM_COEFF_NAME, r);
    r = tbuf_init(s->param.base, sizeof(struct param_block), gen, &g_param_c);
    if (r < 0)
        return seg_fail(SHM_PARAM_NAME, r);

    logmsg(SD_INFO, "shm ready, gen %u (%s)", gen, have_prev ? "prev + 1" : "seeded");
    return 0;
}

struct negotiated {
    enum pcm_fmt fmt;
    unsigned rate;
    snd_pcm_uframes_t period, buffer;
};

static const struct {
    snd_pcm_format_t alsa;
    enum pcm_fmt ours;
} k_formats[] = {
    { SND_PCM_FORMAT_S32_LE, PCM_FMT_S32_LE },
    { SND_PCM_FORMAT_S24_3LE, PCM_FMT_S24_3LE },
    { SND_PCM_FORMAT_S24_LE, PCM_FMT_S24_LE },
};

/* C15/C16: 96 kHz exactly, 48 frames else 96, 2 periods, one of three
 * formats. A refusal of any of those is a config error (20). */
static int negotiate(snd_pcm_t *h, const char *dir, struct negotiated *out) {
    snd_pcm_hw_params_t *hw = NULL;
    snd_pcm_uframes_t period = 0;
    unsigned rate = AUDIOD_RATE;
    size_t f;
    int r, dirn = 0, rc = AUDIOD_EXIT_NEGOTIATE;

    r = snd_pcm_hw_params_malloc(&hw);
    if (r < 0) {
        logmsg(SD_ERR, "%s: hw_params alloc: %s", dir, snd_strerror(r));
        return AUDIOD_EXIT_INTERNAL;
    }
    r = snd_pcm_hw_params_any(h, hw);
    if (r < 0) {
        logmsg(SD_ERR, "%s: hw_params_any: %s", dir, snd_strerror(r));
        rc = AUDIOD_EXIT_INTERNAL;
        goto out;
    }
    r = snd_pcm_hw_params_set_access(h, hw, SND_PCM_ACCESS_MMAP_INTERLEAVED);
    if (r < 0) {
        logmsg(SD_ERR, "%s: mmap interleaved access: %s", dir, snd_strerror(r));
        goto out;
    }
    r = snd_pcm_hw_params_set_channels(h, hw, AUDIOD_CHANNELS);
    if (r < 0) {
        logmsg(SD_ERR, "%s: %u channels: %s", dir, AUDIOD_CHANNELS, snd_strerror(r));
        goto out;
    }
    for (f = 0; f < sizeof k_formats / sizeof k_formats[0]; f++)
        if (snd_pcm_hw_params_test_format(h, hw, k_formats[f].alsa) == 0)
            break;
    if (f == sizeof k_formats / sizeof k_formats[0]) {
        logmsg(SD_ERR, "%s: none of S32_LE, S24_3LE, S24_LE offered", dir);
        goto out;
    }
    r = snd_pcm_hw_params_set_format(h, hw, k_formats[f].alsa);
    if (r < 0) {
        logmsg(SD_ERR, "%s: set format: %s", dir, snd_strerror(r));
        goto out;
    }
    r = snd_pcm_hw_params_set_rate_resample(h, hw, 0);
    if (r < 0) {
        logmsg(SD_ERR, "%s: disable resampling: %s", dir, snd_strerror(r));
        goto out;
    }
    r = snd_pcm_hw_params_set_rate(h, hw, AUDIOD_RATE, 0);
    if (r < 0) {
        logmsg(SD_ERR, "%s: rate %u: %s", dir, AUDIOD_RATE, snd_strerror(r));
        goto out;
    }
    if (snd_pcm_hw_params_test_period_size(h, hw, 48, 0) == 0)
        period = 48;
    else if (snd_pcm_hw_params_test_period_size(h, hw, 96, 0) == 0)
        period = 96;
    else {
        logmsg(SD_ERR, "%s: neither 48 nor 96 frame periods offered", dir);
        goto out;
    }
    r = snd_pcm_hw_params_set_period_size(h, hw, period, 0);
    if (r < 0) {
        logmsg(SD_ERR, "%s: period %lu: %s", dir, period, snd_strerror(r));
        goto out;
    }
    r = snd_pcm_hw_params_set_buffer_size(h, hw, period * AUDIOD_PERIODS);
    if (r < 0) {
        logmsg(SD_ERR, "%s: buffer %lu: %s", dir, period * AUDIOD_PERIODS,
               snd_strerror(r));
        goto out;
    }
    r = snd_pcm_hw_params(h, hw);
    if (r < 0) {
        logmsg(SD_ERR, "%s: commit hw_params: %s", dir, snd_strerror(r));
        goto out;
    }

    /* Read back what was committed. */
    if ((r = snd_pcm_hw_params_get_rate(hw, &rate, &dirn)) < 0 ||
        (r = snd_pcm_hw_params_get_period_size(hw, &out->period, &dirn)) < 0 ||
        (r = snd_pcm_hw_params_get_buffer_size(hw, &out->buffer)) < 0) {
        logmsg(SD_ERR, "%s: read back hw_params: %s", dir, snd_strerror(r));
        rc = AUDIOD_EXIT_INTERNAL;
        goto out;
    }
    out->rate = rate;
    out->fmt = k_formats[f].ours;
    if (rate != AUDIOD_RATE || out->period != period ||
        out->buffer != period * AUDIOD_PERIODS) {
        logmsg(SD_ERR, "%s: got %u Hz, period %lu, buffer %lu", dir, rate,
               out->period, out->buffer);
        goto out;
    }
    logmsg(SD_INFO, "%s: %s, %u Hz, period %lu, buffer %lu", dir,
           snd_pcm_format_name(k_formats[f].alsa), rate, out->period, out->buffer);
    rc = 0;
out:
    snd_pcm_hw_params_free(hw);
    return rc;
}

/* C14: nothing autostarts; a dead audiod stops the stream within ~1 ms. */
static int set_sw(snd_pcm_t *h, const char *dir, snd_pcm_uframes_t period,
                  snd_pcm_uframes_t buffer) {
    snd_pcm_sw_params_t *sw = NULL;
    snd_pcm_uframes_t boundary;
    int r, rc = AUDIOD_EXIT_INTERNAL;

    r = snd_pcm_sw_params_malloc(&sw);
    if (r < 0) {
        logmsg(SD_ERR, "%s: sw_params alloc: %s", dir, snd_strerror(r));
        return rc;
    }
    if ((r = snd_pcm_sw_params_current(h, sw)) < 0 ||
        (r = snd_pcm_sw_params_get_boundary(sw, &boundary)) < 0 ||
        (r = snd_pcm_sw_params_set_start_threshold(h, sw, boundary)) < 0 ||
        (r = snd_pcm_sw_params_set_stop_threshold(h, sw, buffer)) < 0 ||
        (r = snd_pcm_sw_params_set_avail_min(h, sw, period)) < 0 ||
        (r = snd_pcm_sw_params(h, sw)) < 0) {
        logmsg(SD_ERR, "%s: sw_params: %s", dir, snd_strerror(r));
        goto out;
    }
    rc = 0;
out:
    snd_pcm_sw_params_free(sw);
    return rc;
}

static int open_pcm(snd_pcm_t **h, const char *dev, snd_pcm_stream_t stream,
                    const char *dir) {
    int r = snd_pcm_open(h, dev, stream, SND_PCM_NONBLOCK);
    if (r < 0) {
        *h = NULL;
        logmsg(SD_ERR, "%s: open %s: %s", dir, dev, snd_strerror(r));
        return AUDIOD_EXIT_INTERNAL; /* -EBUSY included (C15) */
    }
    return 0;
}

static int setup_pcms(const char *dev) {
    struct negotiated cap, pb;
    int rc;

    if ((rc = open_pcm(&g_cap, dev, SND_PCM_STREAM_CAPTURE, "capture")) != 0 ||
        (rc = open_pcm(&g_pb, dev, SND_PCM_STREAM_PLAYBACK, "playback")) != 0 ||
        (rc = negotiate(g_cap, "capture", &cap)) != 0 ||
        (rc = negotiate(g_pb, "playback", &pb)) != 0)
        return rc;

    if (cap.rate != pb.rate || cap.period != pb.period || cap.buffer != pb.buffer) {
        logmsg(SD_ERR, "capture/playback mismatch: %u/%u Hz, period %lu/%lu, "
               "buffer %lu/%lu", cap.rate, pb.rate, cap.period, pb.period,
               cap.buffer, pb.buffer);
        return AUDIOD_EXIT_NEGOTIATE;
    }
    if ((rc = set_sw(g_cap, "capture", cap.period, cap.buffer)) != 0 ||
        (rc = set_sw(g_pb, "playback", pb.period, pb.buffer)) != 0)
        return rc;

    g_fmt_cap = cap.fmt;
    g_fmt_pb = pb.fmt;
    g_period = cap.period;
    return 0;
}

/* C11: compiled-in defaults on every start, never read from shm. */
static int setup_dsp(void) {
    struct param_block def;

    param_default(&def);
    eq_flat(&g_eq_cur);
    eq_reset(&g_eqs);
    g_bypass = def.bypass != 0;
    g_st.bypass = (uint32_t)g_bypass;
    if (limiter_init(&g_lim, def.ceiling_dbfs, AUDIOD_RATE) != 0 ||
        mute_gate_init(&g_gate, AUDIOD_RATE) != 0 ||
        status_meter_init(&g_meter, AUDIOD_RATE) != 0) {
        logmsg(SD_ERR, "DSP state init failed");
        return AUDIOD_EXIT_INTERNAL;
    }
    return 0;
}

/* ===================================================================== */
/* main thread: watchdog loop                                            */
/* ===================================================================== */

static const char *exit_reason(int code) {
    switch (code) {
    case AUDIOD_EXIT_OK:          return "clean stop";
    case AUDIOD_EXIT_DEVICE_LOST: return "device lost";
    case AUDIOD_EXIT_RELOCK:      return "relock failed repeatedly";
    case AUDIOD_EXIT_RT_SETUP:    return "RT setup failed";
    default:                      return "internal error";
    }
}

/* The soak's heartbeat line (procstat.h), from the last good status read:
 * periods is the RT heartbeat, so it moving between lines is RT liveness. */
static void heartbeat_log(const struct status_block *st, uint64_t now) {
    char res[64];
    int rss_err, fds_err;

    procstat_fmt(res, sizeof res, &rss_err, &fds_err);
    if (rss_err)
        logmsg(SD_ERR, "heartbeat: /proc/self/statm: %s", strerror(-rss_err));
    if (fds_err)
        logmsg(SD_ERR, "heartbeat: /proc/self/fd: %s", strerror(-fds_err));
    logmsg(SD_INFO, "heartbeat uptime=%llus %s periods=%llu xruns=%llu rej_param=%llu "
           "rej_coeff=%llu mute=%u", (unsigned long long)((now - g_start_ns) / NS_PER_S),
           res, (unsigned long long)st->heartbeat, (unsigned long long)st->xruns,
           (unsigned long long)st->rejected_param, (unsigned long long)st->rejected_coeff,
           st->mute_state);
}

/* Runs until the RT thread returns; returns its exit code. Exits 12 itself
 * on a stall (C14). */
static int watchdog(pthread_t rt, const struct segs *s) {
    struct seqlock_reader rd = {0};
    struct status_block snap, last = {0};
    struct stall stall;
    struct timespec tick = { .tv_sec = 0, .tv_nsec = WD_TICK_NS };
    sigset_t sigs;
    uint64_t hb = 0, next_wd = 0, age;
    uint64_t next_hb = g_start_ns + HEARTBEAT_FIRST_NS;
    int ready = 0, r, code;

    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);
    stall_init(&stall);
    r = seqlock_reader_attach(&rd, s->status.base, sizeof(struct status_block));
    if (r < 0) {
        /* Our own mapping: can't fail. Stop the RT thread and report it. */
        logmsg(SD_ERR, "status reader attach: %s", strerror(-r));
        atomic_store(&g_stop, 1);
    }

    for (;;) {
        r = sigtimedwait(&sigs, NULL, &tick);
        if (r == SIGTERM || r == SIGINT) {
            if (!atomic_load(&g_stop))
                logmsg(SD_INFO, "%s: stopping", strsignal(r));
            atomic_store(&g_stop, 1);
        } else if (r < 0 && errno != EAGAIN && errno != EINTR) {
            logmsg(SD_ERR, "sigtimedwait: %s", strerror(errno));
            atomic_store(&g_stop, 1);
        }

        code = atomic_load(&g_rt_exit);
        if (code != RT_RUNNING) {
            r = pthread_join(rt, NULL);
            if (r != 0)
                logmsg(SD_ERR, "pthread_join: %s", strerror(r));
            int err = atomic_load(&g_rt_err);
            logmsg(code ? SD_ERR : SD_INFO, "RT thread exit %d (%s)%s%s", code,
                   exit_reason(code), err ? ": " : "", err ? snd_strerror(err) : "");
            return code;
        }

        if (rd.sl && seqlock_read(&rd, &snap) == 0) {
            hb = snap.heartbeat;
            if (snap.xruns != last.xruns)
                logmsg(SD_WARNING, "xrun: %llu total, relocked",
                       (unsigned long long)snap.xruns);
            if (snap.rejected_param != last.rejected_param)
                logmsg(SD_WARNING, "rejected param block: %llu total",
                       (unsigned long long)snap.rejected_param);
            if (snap.rejected_coeff != last.rejected_coeff)
                logmsg(SD_WARNING, "rejected coeff block: %llu total",
                       (unsigned long long)snap.rejected_coeff);
            if (snap.mute_state != last.mute_state)
                logmsg(SD_INFO, "mute state %u (waiting on 0x%x)",
                       snap.mute_state, snap.mute_reason);
            last = snap;
        } /* else: -EAGAIN keeps the last heartbeat, which is no progress */

        uint64_t now = now_ns();
        if (stall_check(&stall, hb, now, &age)) {
            logmsg(SD_EMERG, "RT thread stalled: heartbeat %llu unchanged for %llu ms",
                   (unsigned long long)hb, (unsigned long long)(age / 1000000u));
            _exit(AUDIOD_EXIT_STALL);
        }

        if (!ready && atomic_load(&g_locked_once)) {
            r = sd_notify(0, "READY=1\nSTATUS=locked, muted until ctld params");
            if (r < 0)
                logmsg(SD_ERR, "sd_notify READY: %s", strerror(-r));
            ready = 1;
            next_wd = now;
        }
        if (ready && now >= next_wd) {
            r = sd_notify(0, "WATCHDOG=1");
            if (r < 0)
                logmsg(SD_ERR, "sd_notify WATCHDOG: %s", strerror(-r));
            next_wd = now + WD_NOTIFY_NS;
        }
        if (now >= next_hb) {
            heartbeat_log(&last, now);
            next_hb = now + HEARTBEAT_EVERY_NS;
        }
    }
}

static void usage(const char *argv0) {
    fprintf(stderr, "usage: %s --device <alsa hw device, e.g. hw:CARD=...>\n", argv0);
}

int main(int argc, char **argv) {
    static const struct option opts[] = {
        { "device", required_argument, NULL, 'd' },
        { NULL, 0, NULL, 0 },
    };
    struct segs segs = {0};
    struct timespec ts;
    pthread_attr_t attr;
    pthread_t rt;
    sigset_t sigs;
    const char *dev = NULL;
    int c, r, rc = AUDIOD_EXIT_INTERNAL, attr_ok = 0;

    while ((c = getopt_long(argc, argv, "d:", opts, NULL)) != -1) {
        if (c == 'd') {
            dev = optarg;
        } else {
            usage(argv[0]);
            return AUDIOD_EXIT_INTERNAL;
        }
    }
    if (!dev || optind != argc) {
        usage(argv[0]);
        return AUDIOD_EXIT_INTERNAL;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        logmsg(SD_ERR, "CLOCK_MONOTONIC: %s", strerror(errno));
        return AUDIOD_EXIT_INTERNAL;
    }
    g_start_ns = (uint64_t)ts.tv_sec * NS_PER_S + (uint64_t)ts.tv_nsec;

    /* Before any thread exists, so the RT thread inherits the mask and
     * only the watchdog loop ever takes these signals. */
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);
    r = pthread_sigmask(SIG_BLOCK, &sigs, NULL);
    if (r != 0) {
        logmsg(SD_ERR, "pthread_sigmask: %s", strerror(r));
        return AUDIOD_EXIT_INTERNAL;
    }

    if ((rc = setup_shm(&segs)) != 0)
        goto cleanup;
    if ((rc = setup_pcms(dev)) != 0)
        goto cleanup;
    if ((rc = setup_dsp()) != 0)
        goto cleanup;

    /* Process-wide, before the RT thread's stack is mapped (C5). */
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        logmsg(SD_ERR, "mlockall: %s", strerror(errno));
        rc = AUDIOD_EXIT_RT_SETUP;
        goto cleanup;
    }

    rc = AUDIOD_EXIT_INTERNAL;
    r = pthread_attr_init(&attr);
    if (r != 0) {
        logmsg(SD_ERR, "pthread_attr_init: %s", strerror(r));
        goto cleanup;
    }
    attr_ok = 1;
    r = pthread_attr_setstacksize(&attr, AUDIOD_RT_STACK);
    if (r != 0) {
        logmsg(SD_ERR, "pthread_attr_setstacksize: %s", strerror(r));
        goto cleanup;
    }
    r = pthread_create(&rt, &attr, rt_main, NULL);
    if (r != 0) {
        logmsg(SD_ERR, "pthread_create: %s", strerror(r));
        goto cleanup;
    }

    rc = watchdog(rt, &segs);

cleanup:
    if (attr_ok)
        pthread_attr_destroy(&attr);
    if (g_pb && (r = snd_pcm_close(g_pb)) < 0)
        logmsg(SD_ERR, "close playback: %s", snd_strerror(r));
    if (g_cap && (r = snd_pcm_close(g_cap)) < 0)
        logmsg(SD_ERR, "close capture: %s", snd_strerror(r));
    /* Segments outlive the process: unmap, never unlink (C12). */
    struct shm_seg *all[] = { &segs.param, &segs.coeff, &segs.ring, &segs.status };
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
        if ((r = shm_seg_close(all[i])) < 0)
            logmsg(SD_ERR, "shm close %s: %s", all[i]->name ? all[i]->name : "?",
                   strerror(-r));
    return rc;
}
