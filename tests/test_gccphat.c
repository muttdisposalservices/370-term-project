/* GCC-PHAT delay estimation (analysis/gccphat.c). Synthetic streams: white
 * noise on Source, System = gain * Source delayed by d frames (plus noise),
 * read in overlapping windows the way analyzerd reads the ring. */
#include "test.h"
#include "../analysis/gccphat.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RATE  96000.0
#define LO_HZ 100.0
#define HI_HZ 8000.0
#define ALPHA (1.0 / 8.0)
#define GAIN  0.05 /* the mic channel is quiet (C17) */

/* Small size for the bulk of the tests (fast under valgrind). */
#define N    4096u
#define LAG  1000u
#define HOP  1024u

#define PAD  20000u /* > any |d| used */

static uint64_t g_rng = 0x9e3779b97f4a7c15u;

/* Deterministic uniform value in [-1, 1). */
static double rnd(void) {
    g_rng = g_rng * 6364136223846793005u + 1442695040888963407u;
    return (double)(g_rng >> 11) / (double)(1u << 31) / (double)(1u << 22) * 2.0 - 1.0;
}

enum sys_kind { SYS_DELAYED, SYS_HALF, SYS_UNCORRELATED };

/* Interleaved stream of n + (hops - 1) * hop frames. With SYS_DELAYED,
 * System[t] = GAIN * Source[t - d] + GAIN * noise * u, u uniform like the
 * Source, so noise is the noise-to-signal amplitude ratio. A negative d
 * means System leads. SYS_HALF averages Source[t - d] and Source[t - d - 1]:
 * a linear-phase 2-tap filter, so the true lag is exactly d + 0.5. */
static float *stream(size_t n, size_t hop, unsigned hops, long d, double noise,
                     enum sys_kind kind) {
    size_t len = n + (size_t)(hops - 1) * hop;
    double *s = malloc((len + 2u * PAD) * sizeof(*s));
    float *b = malloc(len * 2u * sizeof(*b));

    if (!s || !b) {
        free(s);
        free(b);
        return NULL;
    }
    for (size_t i = 0; i < len + 2u * PAD; i++)
        s[i] = rnd();
    for (size_t t = 0; t < len; t++) {
        b[2 * t] = (float)s[t + PAD];
        size_t at = (size_t)((long)(t + PAD) - d);
        if (kind == SYS_DELAYED)
            b[2 * t + 1] = (float)(GAIN * s[at] + GAIN * noise * rnd());
        else if (kind == SYS_HALF)
            b[2 * t + 1] = (float)(GAIN * 0.5 * (s[at] + s[at - 1]));
        else
            b[2 * t + 1] = (float)(GAIN * rnd());
    }
    free(s);
    return b;
}

/* Runs hops windows of buf through g; *e is the last estimate. Returns the
 * number of updates that didn't return 0. */
static int run(struct gcc *g, const float *buf, size_t hop, unsigned hops,
               struct gcc_est *e) {
    int bad = 0;

    for (unsigned h = 0; h < hops; h++)
        if (gcc_update(g, buf + 2u * h * hop, e) != 0)
            bad++;
    return bad;
}

/* One fresh estimator over one stream. Returns 0 if it ran. */
static int estimate(long d, double noise, enum sys_kind kind, unsigned hops,
                    struct gcc_est *e) {
    struct gcc g;
    float *b = stream(N, HOP, hops, d, noise, kind);
    int ok = b && gcc_init(&g, N, LAG, ALPHA, RATE, LO_HZ, HI_HZ) == 0;

    if (ok) {
        TEST_EQ(run(&g, b, HOP, hops, e), 0);
        gcc_free(&g);
    }
    free(b);
    return ok ? 0 : -1;
}

static void test_init_rejects(void) {
    struct gcc g;

    TEST_EQ(gcc_init(NULL, N, LAG, ALPHA, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, 0, 1, ALPHA, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, 3, 1, ALPHA, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, 6000, 1, ALPHA, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, N / 2, ALPHA, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, LAG, 0.0, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, LAG, 1.5, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, LAG, NAN, RATE, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, LAG, ALPHA, 0.0, LO_HZ, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, LAG, ALPHA, RATE, -1.0, HI_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, LAG, ALPHA, RATE, HI_HZ, LO_HZ), -EINVAL);
    TEST_EQ(gcc_init(&g, N, LAG, ALPHA, RATE, LO_HZ, RATE), -EINVAL);
    /* A band between two bins holds none: bins are rate / n = 1 Hz apart. */
    TEST_EQ(gcc_init(&g, 8, 1, ALPHA, 8.0, 1.2, 1.8), -EINVAL);
    TEST_EQ(g.n, 0u); /* zeroed on failure */
    gcc_free(&g);

    TEST_EQ(gcc_init(&g, N, LAG, ALPHA, RATE, LO_HZ, HI_HZ), 0);
    gcc_free(&g);
    gcc_free(&g);
    gcc_free(NULL);
}

/* Integer delays, including both ends of the search, to within 0.1 frame. */
static void test_delays(void) {
    static const long ds[] = {0, 1, 37, 500, LAG};

    for (size_t i = 0; i < sizeof(ds) / sizeof(ds[0]); i++) {
        struct gcc_est e = {0};
        TEST_EQ(estimate(ds[i], 0.0, SYS_DELAYED, 8, &e), 0);
        TEST_NEAR(e.delay_frames, (double)ds[i], 0.1);
        TEST_CHECK(e.peak > 0.8);
    }
}

/* Half-frame lags: the parabolic interpolation must land between the two
 * equal neighbours, not a frame off to either side. */
static void test_fractional(void) {
    static const long ds[] = {0, 37, 500};

    for (size_t i = 0; i < sizeof(ds) / sizeof(ds[0]); i++) {
        struct gcc_est e = {0};
        TEST_EQ(estimate(ds[i], 0.0, SYS_HALF, 8, &e), 0);
        TEST_NEAR(e.delay_frames, (double)ds[i] + 0.5, 0.05);
    }
}

/* Correlated: coherence near 1. Uncorrelated: coherence and peak low once
 * the smoothing has averaged enough windows. */
static void test_coherence(void) {
    struct gcc_est c = {0}, u = {0};

    TEST_EQ(estimate(37, 0.0, SYS_DELAYED, 40, &c), 0);
    TEST_CHECK(c.coherence > 0.9);
    TEST_CHECK(c.coherence <= 1.0 + 1e-9);

    TEST_EQ(estimate(37, 0.0, SYS_UNCORRELATED, 40, &u), 0);
    TEST_CHECK(u.coherence < 0.2);
    TEST_CHECK(u.coherence >= 0.0);
    TEST_CHECK(u.peak < 0.3);
}

/* Noise 10x the System signal's power (-10 dB SNR): the delay is still
 * found, and coherence drops well below the clean case. */
static void test_noise(void) {
    struct gcc_est clean = {0}, noisy = {0};

    TEST_EQ(estimate(37, 0.0, SYS_DELAYED, 40, &clean), 0);
    TEST_EQ(estimate(37, sqrt(10.0), SYS_DELAYED, 40, &noisy), 0);
    TEST_NEAR(noisy.delay_frames, 37.0, 0.5);
    TEST_CHECK(noisy.peak > 0.3);
    TEST_CHECK(noisy.coherence < 0.5 * clean.coherence);
}

/* System leading Source isn't a causal lag: no real peak in 0..max_lag. */
static void test_lead_not_found(void) {
    struct gcc_est e = {0};

    TEST_EQ(estimate(-37, 0.0, SYS_DELAYED, 40, &e), 0);
    TEST_CHECK(e.peak < 0.2);
}

/* A NaN resets the state instead of poisoning it; gcc_reset does the same.
 * A freshly seeded state has coherence exactly 1 (a single window), which
 * is how a reset is seen from outside. */
static void test_nonfinite_and_reset(void) {
    struct gcc g;
    struct gcc_est e = {0}, sentinel = { .delay_frames = -7.0, .peak = -7.0,
                                         .coherence = -7.0 };
    float *b = stream(N, HOP, 40, 37, 0.0, SYS_UNCORRELATED);
    float *nan_win = malloc((size_t)N * 2u * sizeof(*nan_win));

    if (!b || !nan_win || gcc_init(&g, N, LAG, ALPHA, RATE, LO_HZ, HI_HZ) != 0) {
        TEST_CHECK(0);
        free(b);
        free(nan_win);
        return;
    }

    /* Averaged uncorrelated windows: coherence well below 1. */
    TEST_EQ(run(&g, b, HOP, 40, &e), 0);
    TEST_CHECK(e.coherence < 0.5);

    memcpy(nan_win, b, (size_t)N * 2u * sizeof(*nan_win));
    nan_win[2 * 100 + 1] = NAN;
    e = sentinel;
    TEST_EQ(gcc_update(&g, nan_win, &e), -ERANGE);
    TEST_EQ(memcmp(&e, &sentinel, sizeof(e)), 0); /* untouched */

    /* Next window seeds a fresh state. */
    TEST_EQ(gcc_update(&g, b, &e), 0);
    TEST_NEAR(e.coherence, 1.0, 1e-9);
    TEST_CHECK(isfinite(e.delay_frames));

    /* Averaged again, then gcc_reset: seeded again. */
    TEST_EQ(run(&g, b, HOP, 40, &e), 0);
    TEST_CHECK(e.coherence < 0.5);
    gcc_reset(&g);
    TEST_EQ(gcc_update(&g, b, &e), 0);
    TEST_NEAR(e.coherence, 1.0, 1e-9);

    /* Infinity is caught too. */
    nan_win[2 * 100 + 1] = INFINITY;
    TEST_EQ(gcc_update(&g, nan_win, &e), -ERANGE);

    gcc_free(&g);
    free(b);
    free(nan_win);

    /* After a NaN, a correlated stream is still estimated correctly. */
    float *c = stream(N, HOP, 8, 37, 0.0, SYS_DELAYED);
    if (!c || gcc_init(&g, N, LAG, ALPHA, RATE, LO_HZ, HI_HZ) != 0) {
        TEST_CHECK(0);
        free(c);
        return;
    }
    float saved = c[2 * 5];
    c[2 * 5] = NAN;
    TEST_EQ(gcc_update(&g, c, &e), -ERANGE);
    c[2 * 5] = saved;
    TEST_EQ(run(&g, c, HOP, 8, &e), 0);
    TEST_NEAR(e.delay_frames, 37.0, 0.1);
    gcc_free(&g);
    free(c);
}

/* analyzerd's own sizes: 32768 window, 9600 max lag, 8192 hop, at 96 kHz.
 * 50 ms delay. Coherence carries the same-window bias, rho^2 = 0.75 once
 * fully averaged (gccphat.h), and reads nearer 0.79 after these 4 windows,
 * so it is checked only loosely. */
static void test_full_size(void) {
    struct gcc g;
    struct gcc_est e = {0};
    float *b = stream(32768, 8192, 4, 4800, 0.0, SYS_DELAYED);

    if (!b || gcc_init(&g, 32768, 9600, ALPHA, RATE, LO_HZ, HI_HZ) != 0) {
        TEST_CHECK(0);
        free(b);
        return;
    }
    TEST_EQ(run(&g, b, 8192, 4, &e), 0);
    TEST_NEAR(e.delay_frames, 4800.0, 0.1);
    TEST_NEAR(e.delay_frames * 1000.0 / RATE, 50.0, 0.01);
    TEST_CHECK(e.peak > 0.8);
    TEST_CHECK(e.coherence > 0.7);
    gcc_free(&g);
    free(b);
}

int main(void) {
    test_init_rejects();
    test_delays();
    test_fractional();
    test_coherence();
    test_noise();
    test_lead_not_found();
    test_nonfinite_and_reset();
    test_full_size();
    return test_failures();
}
