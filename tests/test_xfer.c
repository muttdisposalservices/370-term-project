/* Transfer function H(f) in third-octave bands (analysis/xfer.c).
 * Synthetic streams: white noise on Source, System = GAIN * (filtered)
 * Source delayed by d frames (plus noise). Windows are read the way
 * analyzerd reads its history: System over the newest n frames, Source
 * from the same interleaved buffer `align` frames earlier. */
#include "test.h"
#include "../analysis/xfer.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RATE  96000.0
#define ALPHA (1.0 / 8.0)
#define SLOW  (1.0 / 32.0) /* analyzerd's AZ_H_ALPHA */
#define GAIN  0.05         /* the mic channel is quiet (C17) */

/* Small size for the bulk of the tests (fast under valgrind). */
#define N    4096u
#define HOP  1024u
#define LEAD 1000u /* history before the first System window: >= any align */
#define PAD  20000u

/* Hann autocorrelation rho(tau)^2 at tau = 600 / 4096 and 4800 / 32768. */
#define RHO2_0146 0.7531

static uint64_t g_rng = 0x9e3779b97f4a7c15u;

/* Deterministic uniform value in [-1, 1). */
static double rnd(void) {
    g_rng = g_rng * 6364136223846793005u + 1442695040888963407u;
    return (double)(g_rng >> 11) / (double)(1u << 31) / (double)(1u << 22) * 2.0 - 1.0;
}

enum sys_kind { SYS_DELAYED, SYS_LOWPASS, SYS_UNCORRELATED };

#define LP_A 0.8 /* one-pole low-pass: y[t] = (1 - a) x[t] + a y[t - 1] */

/* |H|^2 of the one-pole low-pass at bin k of an n-point transform. */
static double lp_gain2(size_t k, size_t n) {
    double w = 6.28318530717958647692 * (double)k / (double)n;

    return (1.0 - LP_A) * (1.0 - LP_A) / (1.0 - 2.0 * LP_A * cos(w) + LP_A * LP_A);
}

/* Interleaved stream of lead + n + (hops - 1) * hop frames.
 * System[t] = GAIN * F(Source)[t - d] + GAIN * noise * u, u uniform like
 * Source, so noise is the noise-to-signal amplitude ratio of a flat F. */
static float *stream(size_t n, size_t hop, unsigned hops, size_t lead, long d,
                     double noise, enum sys_kind kind) {
    size_t len = lead + n + (size_t)(hops - 1) * hop;
    double *s = malloc((len + 2u * PAD) * sizeof(*s));
    double *f = malloc((len + 2u * PAD) * sizeof(*f));
    float *b = malloc(len * 2u * sizeof(*b));

    if (!s || !f || !b) {
        free(s);
        free(f);
        free(b);
        return NULL;
    }
    for (size_t i = 0; i < len + 2u * PAD; i++)
        s[i] = rnd();
    f[0] = s[0];
    for (size_t i = 1; i < len + 2u * PAD; i++)
        f[i] = kind == SYS_LOWPASS ? (1.0 - LP_A) * s[i] + LP_A * f[i - 1] : s[i];
    for (size_t t = 0; t < len; t++) {
        size_t at = (size_t)((long)(t + PAD) - d);

        b[2 * t] = (float)s[t + PAD];
        if (kind == SYS_UNCORRELATED)
            b[2 * t + 1] = (float)(GAIN * rnd());
        else
            b[2 * t + 1] = (float)(GAIN * f[at] + GAIN * noise * rnd());
    }
    free(s);
    free(f);
    return b;
}

/* Runs hops windows through x, Source taken align frames before System.
 * *e is the last estimate. Returns the number of updates that failed. */
static int run(struct xfer *x, const float *buf, size_t hop, unsigned hops,
               size_t lead, size_t align, struct xfer_est *e) {
    int bad = 0;

    for (unsigned h = 0; h < hops; h++) {
        size_t start = lead + (size_t)h * hop;

        if (xfer_update(x, buf + 2u * (start - align), buf + 2u * start + 1u, 2u, e) != 0)
            bad++;
    }
    return bad;
}

/* One fresh estimator over one stream at size N. Returns 0 if it ran. */
static int estimate(long d, size_t align, double noise, enum sys_kind kind,
                    double alpha, unsigned hops, struct xfer_est *e) {
    struct xfer x;
    float *b = stream(N, HOP, hops, LEAD, d, noise, kind);
    int ok = b && xfer_init(&x, N, alpha, RATE) == 0;

    if (ok) {
        TEST_EQ(run(&x, b, HOP, hops, LEAD, align, e), 0);
        xfer_free(&x);
    }
    free(b);
    return ok ? 0 : -1;
}

static double mean_gain(const struct xfer_est *e) {
    double m = 0.0;

    for (size_t b = 0; b < XFER_BANDS; b++)
        m += e->gain_db[b];
    return m / XFER_BANDS;
}

static void test_init_rejects(void) {
    struct xfer x;

    TEST_EQ(xfer_init(NULL, N, ALPHA, RATE), -EINVAL);
    TEST_EQ(xfer_init(&x, 0, ALPHA, RATE), -EINVAL);
    TEST_EQ(xfer_init(&x, 6000, ALPHA, RATE), -EINVAL);
    TEST_EQ(xfer_init(&x, N, 0.0, RATE), -EINVAL);
    TEST_EQ(xfer_init(&x, N, 1.5, RATE), -EINVAL);
    TEST_EQ(xfer_init(&x, N, NAN, RATE), -EINVAL);
    TEST_EQ(xfer_init(&x, N, ALPHA, 0.0), -EINVAL);
    TEST_EQ(xfer_init(&x, N, ALPHA, 15000.0), -EINVAL); /* 8 kHz > rate / 2 */
    /* 1024 points: 93.75 Hz bins, so the 100-126 Hz band holds none. */
    TEST_EQ(xfer_init(&x, 1024, ALPHA, RATE), -EINVAL);
    TEST_EQ(x.n, 0u); /* zeroed on failure */
    TEST_EQ(x.band_hi[0], 0u);
    xfer_free(&x);

    TEST_EQ(xfer_init(&x, N, ALPHA, RATE), 0);
    xfer_free(&x);
    xfer_free(&x);
    xfer_free(NULL);
}

/* The 19 bands tile 100 Hz - 8 kHz with no gap or overlap, and each starts
 * at the first bin at or above 100 * 2^(b/3) Hz. */
static void test_band_layout(void) {
    static const size_t ns[] = {N, 32768};

    for (size_t i = 0; i < sizeof(ns) / sizeof(ns[0]); i++) {
        struct xfer x;
        double bin_hz = RATE / (double)ns[i];

        if (xfer_init(&x, ns[i], ALPHA, RATE) != 0) {
            TEST_CHECK(0);
            continue;
        }
        TEST_EQ(x.band_lo[0], (size_t)ceil(100.0 / bin_hz));
        TEST_EQ(x.band_hi[XFER_BANDS - 1], (size_t)floor(8000.0 / bin_hz));
        for (size_t b = 0; b < XFER_BANDS; b++) {
            double edge = 100.0 * pow(2.0, (double)b / 3.0);

            TEST_CHECK(x.band_lo[b] <= x.band_hi[b]);
            TEST_CHECK((double)x.band_lo[b] * bin_hz >= edge - 1e-9);
            TEST_CHECK((double)(x.band_lo[b] - 1) * bin_hz < edge);
            if (b > 0)
                TEST_EQ(x.band_lo[b], x.band_hi[b - 1] + 1);
        }
        xfer_free(&x);
    }
}

/* System = GAIN * Source delayed by d, aligned by d: every band reads
 * 20 log10(GAIN) and coherence is 1, after a single window or many. */
static void test_flat_gain(void) {
    static const long ds[] = {0, 600};
    const double want = 20.0 * log10(GAIN);

    for (size_t i = 0; i < sizeof(ds) / sizeof(ds[0]); i++) {
        struct xfer_est e = {0};

        TEST_EQ(estimate(ds[i], (size_t)ds[i], 0.0, SYS_DELAYED, ALPHA, 1, &e), 0);
        for (size_t b = 0; b < XFER_BANDS; b++) {
            TEST_NEAR(e.gain_db[b], want, 1e-3);
            TEST_NEAR(e.coh[b], 1.0, 1e-6);
        }

        TEST_EQ(estimate(ds[i], (size_t)ds[i], 0.0, SYS_DELAYED, ALPHA, 20, &e), 0);
        for (size_t b = 0; b < XFER_BANDS; b++) {
            TEST_NEAR(e.gain_db[b], want, 0.1);
            TEST_CHECK(e.coh[b] > 0.99);
        }
        TEST_CHECK(e.coherence > 0.99);
        TEST_CHECK(e.coherence <= 1.0 + 1e-9);
    }
}

/* A one-pole low-pass on System: each band reads the mean of the analytic
 * |H|^2 over its bins (Source is white, so the power weighting is even).
 * This checks H1 and the band reduction against a shaped response. */
static void test_shaped(void) {
    struct xfer layout;
    struct xfer_est e = {0};

    if (xfer_init(&layout, N, ALPHA, RATE) != 0) {
        TEST_CHECK(0);
        return;
    }
    TEST_EQ(estimate(37, 37, 0.0, SYS_LOWPASS, ALPHA, 40, &e), 0);
    for (size_t b = 0; b < XFER_BANDS; b++) {
        double g2 = 0.0;
        size_t cnt = 0;

        for (size_t k = layout.band_lo[b]; k <= layout.band_hi[b]; k++, cnt++)
            g2 += lp_gain2(k, N);
        TEST_NEAR(e.gain_db[b], 20.0 * log10(GAIN) + 10.0 * log10(g2 / (double)cnt), 0.2);
        TEST_CHECK(e.coh[b] > 0.95);
    }
    /* The shape is really there: the top band is well below the bottom. */
    TEST_CHECK(e.gain_db[0] - e.gain_db[XFER_BANDS - 1] > 6.0);
    xfer_free(&layout);
}

/* Uncorrelated mic noise as strong as the signal (0 dB SNR): H1 stays on
 * the clean gain, where sqrt(Syy / Sxx) would read +3 dB, and coherence is
 * SNR / (1 + SNR) = 0.5 plus the small 1/n_eff estimation bias. */
static void test_noise(void) {
    struct xfer_est clean = {0}, noisy = {0};

    TEST_EQ(estimate(37, 37, 0.0, SYS_DELAYED, SLOW, 200, &clean), 0);
    TEST_EQ(estimate(37, 37, 1.0, SYS_DELAYED, SLOW, 200, &noisy), 0);
    TEST_NEAR(mean_gain(&noisy), mean_gain(&clean), 0.3);
    for (size_t b = 0; b < XFER_BANDS; b++)
        TEST_NEAR(noisy.gain_db[b], clean.gain_db[b], 1.5);
    TEST_CHECK(noisy.coherence > 0.4 && noisy.coherence < 0.6);
}

/* The same-span bias this module exists to remove. d = 600 at n = 4096 is
 * tau = 0.146, the 50 ms case at analyzerd's size. Aligned: coherence ~1.
 * Not aligned: coherence ~rho^2 = 0.75 and |H| ~rho low (-1.2 dB). */
static void test_alignment(void) {
    struct xfer_est al = {0}, un = {0};

    TEST_EQ(estimate(600, 600, 0.0, SYS_DELAYED, SLOW, 100, &al), 0);
    TEST_EQ(estimate(600, 0, 0.0, SYS_DELAYED, SLOW, 100, &un), 0);
    TEST_CHECK(al.coherence > 0.95);
    TEST_NEAR(un.coherence, RHO2_0146, 0.05);
    TEST_NEAR(mean_gain(&un) - mean_gain(&al), 10.0 * log10(RHO2_0146), 0.3);
}

/* Uncorrelated System: nothing to trust. All-zero Source: still finite,
 * every band untrusted. */
static void test_untrusted(void) {
    struct xfer x;
    struct xfer_est e = {0};
    float *b;

    TEST_EQ(estimate(0, 0, 0.0, SYS_UNCORRELATED, SLOW, 200, &e), 0);
    TEST_CHECK(e.coherence < 0.1);
    TEST_CHECK(e.coherence >= 0.0);
    for (size_t i = 0; i < XFER_BANDS; i++)
        TEST_CHECK(e.coh[i] < 0.3);

    b = stream(N, HOP, 4, LEAD, 0, 0.0, SYS_UNCORRELATED);
    if (!b || xfer_init(&x, N, ALPHA, RATE) != 0) {
        TEST_CHECK(0);
        free(b);
        return;
    }
    for (size_t t = 0; t < LEAD + N + 3u * HOP; t++)
        b[2 * t] = 0.0f;
    TEST_EQ(run(&x, b, HOP, 4, LEAD, 0, &e), 0);
    TEST_EQ(e.coherence, 0.0);
    for (size_t i = 0; i < XFER_BANDS; i++) {
        TEST_EQ(e.coh[i], 0.0);
        TEST_EQ(e.gain_db[i], 0.0);
    }
    xfer_free(&x);
    free(b);
}

/* A NaN or Inf resets the state instead of poisoning it; xfer_reset does
 * the same. A freshly seeded state has coherence exactly 1 (a single
 * window), which is how a reset is seen from outside. */
static void test_nonfinite_and_reset(void) {
    struct xfer x;
    struct xfer_est e = {0}, sentinel;
    float *b = stream(N, HOP, 40, LEAD, 0, 0.0, SYS_UNCORRELATED);

    memset(&sentinel, 0x5A, sizeof(sentinel));
    if (!b || xfer_init(&x, N, ALPHA, RATE) != 0) {
        TEST_CHECK(0);
        free(b);
        return;
    }

    TEST_EQ(run(&x, b, HOP, 40, LEAD, 0, &e), 0);
    TEST_CHECK(e.coherence < 0.5);

    float saved = b[2 * (LEAD + 100) + 1];
    b[2 * (LEAD + 100) + 1] = NAN;
    e = sentinel;
    TEST_EQ(xfer_update(&x, b + 2u * LEAD, b + 2u * LEAD + 1u, 2u, &e), -ERANGE);
    TEST_EQ(memcmp(&e, &sentinel, sizeof(e)), 0); /* untouched */
    b[2 * (LEAD + 100) + 1] = INFINITY;
    TEST_EQ(xfer_update(&x, b + 2u * LEAD, b + 2u * LEAD + 1u, 2u, &e), -ERANGE);
    b[2 * (LEAD + 100) + 1] = saved;

    /* Next window seeds a fresh state. */
    TEST_EQ(xfer_update(&x, b + 2u * LEAD, b + 2u * LEAD + 1u, 2u, &e), 0);
    TEST_NEAR(e.coherence, 1.0, 1e-9);

    /* Averaged again, then xfer_reset: seeded again. */
    TEST_EQ(run(&x, b, HOP, 40, LEAD, 0, &e), 0);
    TEST_CHECK(e.coherence < 0.5);
    xfer_reset(&x);
    TEST_EQ(xfer_update(&x, b + 2u * LEAD, b + 2u * LEAD + 1u, 2u, &e), 0);
    TEST_NEAR(e.coherence, 1.0, 1e-9);
    xfer_free(&x);
    free(b);

    /* After a NaN in Source, a correlated stream is still estimated. */
    float *c = stream(N, HOP, 8, LEAD, 37, 0.0, SYS_DELAYED);
    if (!c || xfer_init(&x, N, ALPHA, RATE) != 0) {
        TEST_CHECK(0);
        free(c);
        return;
    }
    saved = c[2 * (LEAD - 37 + 5)];
    c[2 * (LEAD - 37 + 5)] = NAN;
    TEST_EQ(xfer_update(&x, c + 2u * (LEAD - 37), c + 2u * LEAD + 1u, 2u, &e), -ERANGE);
    c[2 * (LEAD - 37 + 5)] = saved;
    TEST_EQ(run(&x, c, HOP, 8, LEAD, 37, &e), 0);
    for (size_t i = 0; i < XFER_BANDS; i++)
        TEST_NEAR(e.gain_db[i], 20.0 * log10(GAIN), 0.1);
    xfer_free(&x);
    free(c);
}

/* analyzerd's own sizes: 32768 window, 8192 hop, 96 kHz, a 50 ms delay
 * read out of one interleaved history buffer as main.c does. The unaligned
 * run averages 16 windows: with only 4 the coherence estimate still sits
 * about 0.04 above rho^2 (small-sample bias, (1 - gamma^2) / n_eff), which
 * is where an earlier "0.80 at 50 ms" figure came from. */
static void test_full_size(void) {
    const size_t n = 32768, hop = 8192, lead = 16384;
    const long d = 4800;
    struct xfer x;
    struct xfer_est al = {0}, un = {0};
    float *b = stream(n, hop, 16, lead, d, 0.0, SYS_DELAYED);

    if (!b || xfer_init(&x, n, ALPHA, RATE) != 0) {
        TEST_CHECK(0);
        free(b);
        return;
    }
    TEST_EQ(run(&x, b, hop, 4, lead, (size_t)d, &al), 0);
    for (size_t i = 0; i < XFER_BANDS; i++) {
        TEST_NEAR(al.gain_db[i], 20.0 * log10(GAIN), 0.1);
        TEST_CHECK(al.coh[i] > 0.99);
    }
    TEST_CHECK(al.coherence > 0.99);

    xfer_reset(&x);
    TEST_EQ(run(&x, b, hop, 16, lead, 0, &un), 0);
    TEST_NEAR(un.coherence, RHO2_0146, 0.05);

    xfer_free(&x);
    free(b);
}

int main(void) {
    test_init_rejects();
    test_band_layout();
    test_flat_gain();
    test_shaped();
    test_noise();
    test_alignment();
    test_untrusted();
    test_nonfinite_and_reset();
    test_full_size();
    return test_failures();
}
