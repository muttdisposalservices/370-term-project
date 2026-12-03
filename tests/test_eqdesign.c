/* EQ design: band gains -> peaking biquads (analysis/eqdesign.c). */
#include "test.h"
#include "../analysis/eqdesign.h"
#include "../analysis/xfer.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

#define RATE 96000.0

static uint64_t g_rng = 0x9e3779b97f4a7c15u;

/* Deterministic uniform value in [0, 1). */
static double rnd01(void) {
    g_rng = g_rng * 6364136223846793005u + 1442695040888963407u;
    return (double)(g_rng >> 11) / 9007199254740992.0;
}

/* Largest |cascade - want| over the band centres. */
static double centre_err(const struct eq_design *d, const struct eq_coefs *c,
                         const double want[EQ_BANDS]) {
    double worst = 0.0;

    for (size_t b = 0; b < EQ_BANDS; b++) {
        double e = fabs(eqd_cascade_db(c, d->fc[b], RATE) - want[b]);
        if (e > worst)
            worst = e;
    }
    return worst;
}

static void test_init(void) {
    struct eq_design d;

    TEST_EQ(eqd_init(NULL, RATE), -EINVAL);
    TEST_EQ(eqd_init(&d, 0.0), -EINVAL);
    TEST_EQ(eqd_init(&d, NAN), -EINVAL);
    TEST_EQ(eqd_init(&d, 15000.0), -EINVAL); /* 8 kHz > rate / 2 */
    TEST_EQ(eqd_init(&d, RATE), 0);

    /* Geometric centres of the xfer.h bands; the last is capped at 8 kHz. */
    TEST_NEAR(d.fc[0], sqrt(100.0 * 100.0 * cbrt(2.0)), 1e-9);
    TEST_NEAR(d.fc[EQ_BANDS - 1], sqrt(6400.0 * 8000.0), 1e-9);
    for (size_t b = 0; b + 2 < EQ_BANDS; b++)
        TEST_NEAR(d.fc[b + 1] / d.fc[b], cbrt(2.0), 1e-12);
    TEST_NEAR(d.q, 2.871, 1e-3); /* half an octave */
}

/* RBJ peaking: unity at 0 dB, exactly the gain at f0, a cut mirrors the
 * boost, and little effect far away. */
static void test_peak(void) {
    static const double fs[] = {20.0, 300.0, 999.0, 1000.0, 1200.0, 5000.0, 40000.0};
    struct biquad_coef k, up, dn;

    eqd_peak(&k, 1000.0, 2.871, 0.0, RATE);
    TEST_NEAR(k.b0, 1.0, 1e-15);
    TEST_EQ(k.b1, k.a1);
    TEST_NEAR(k.b2, k.a2, 1e-15);

    eqd_peak(&up, 1000.0, 2.871, 6.0, RATE);
    eqd_peak(&dn, 1000.0, 2.871, -6.0, RATE);
    TEST_NEAR(eqd_resp_db(&up, 1000.0, RATE), 6.0, 1e-9);
    for (size_t i = 0; i < sizeof(fs) / sizeof(fs[0]); i++) {
        TEST_NEAR(eqd_resp_db(&k, fs[i], RATE), 0.0, 1e-9);
        TEST_NEAR(eqd_resp_db(&dn, fs[i], RATE), -eqd_resp_db(&up, fs[i], RATE), 1e-9);
    }
    TEST_CHECK(fabs(eqd_resp_db(&up, 20.0, RATE)) < 0.1);
    TEST_CHECK(fabs(eqd_resp_db(&up, 40000.0, RATE)) < 0.1);
}

/* Why eqd_solve exists: with every filter at +6 dB the bands overlap to
 * well over +6 at the centres (+9.6 to +13.3 dB measured). */
static void test_overlap(void) {
    struct eq_design d;
    struct eq_coefs c;

    if (eqd_init(&d, RATE) != 0) {
        TEST_CHECK(0);
        return;
    }
    for (size_t b = 0; b < EQ_BANDS; b++)
        eqd_peak(&c.band[b], d.fc[b], d.q, 6.0, RATE);
    for (size_t b = 0; b < EQ_BANDS; b++)
        TEST_CHECK(eqd_cascade_db(&c, d.fc[b], RATE) > 9.0);
}

static void test_solve(void) {
    struct eq_design d;
    struct eq_coefs c;
    double want[EQ_BANDS];
    double worst = 0.0;

    if (eqd_init(&d, RATE) != 0) {
        TEST_CHECK(0);
        return;
    }

    /* Flat: unity everywhere. */
    memset(want, 0, sizeof want);
    TEST_EQ(eqd_solve(&d, want, &c), 0);
    TEST_CHECK(eq_coefs_valid(&c));
    TEST_CHECK(centre_err(&d, &c, want) < 1e-9);

    /* Random targets inside the solver's caps (measured: 0.05 dB). */
    for (int t = 0; t < 20; t++) {
        for (size_t b = 0; b < EQ_BANDS; b++)
            want[b] = -12.0 + 15.0 * rnd01();
        TEST_EQ(eqd_solve(&d, want, &c), 0);
        TEST_CHECK(eq_coefs_valid(&c));
        if (centre_err(&d, &c, want) > worst)
            worst = centre_err(&d, &c, want);
    }
    TEST_CHECK(worst < 0.1);

    /* The worst shape the caps allow (measured: 0.59 dB). */
    for (size_t b = 0; b < EQ_BANDS; b++)
        want[b] = b % 2 ? -12.0 : 3.0;
    TEST_EQ(eqd_solve(&d, want, &c), 0);
    TEST_CHECK(centre_err(&d, &c, want) < 0.7);

    /* Constant -12 dB: the ripple between centres stays small (measured
     * -12.21 .. -11.40 dB across 112 Hz - 7.2 kHz). */
    for (size_t b = 0; b < EQ_BANDS; b++)
        want[b] = -12.0;
    TEST_EQ(eqd_solve(&d, want, &c), 0);
    for (int i = 0; i <= 400; i++) {
        double f = d.fc[0] * pow(d.fc[EQ_BANDS - 1] / d.fc[0], i / 400.0);
        double r = eqd_cascade_db(&c, f, RATE);
        TEST_CHECK(r > -12.35 && r < -11.3);
    }
}

static void test_solve_rejects(void) {
    struct eq_design d;
    struct eq_coefs c, before;
    double want[EQ_BANDS];

    if (eqd_init(&d, RATE) != 0) {
        TEST_CHECK(0);
        return;
    }
    memset(&c, 0x5a, sizeof c);
    before = c;

    memset(want, 0, sizeof want);
    want[7] = NAN;
    TEST_EQ(eqd_solve(&d, want, &c), -EINVAL);
    want[7] = INFINITY;
    TEST_EQ(eqd_solve(&d, want, &c), -EINVAL);

    /* +-20 dB alternating needs filters near +-45 dB: refused. */
    for (size_t b = 0; b < EQ_BANDS; b++)
        want[b] = b % 2 ? -20.0 : 20.0;
    TEST_EQ(eqd_solve(&d, want, &c), -ERANGE);
    TEST_EQ(memcmp(&c, &before, sizeof c), 0);
}

/* The response formula matches what biquad.c actually runs: a sine at a
 * band centre through eq_process comes out at the computed gain. */
static void test_matches_biquad(void) {
    static const size_t bands[] = {0, 9, EQ_BANDS - 1};
    enum { LEN = 96000, TAIL = 48000 };
    static double buf[LEN];
    struct eq_design d;
    struct eq_coefs c;
    struct eq_state s;
    double want[EQ_BANDS];

    if (eqd_init(&d, RATE) != 0) {
        TEST_CHECK(0);
        return;
    }
    for (size_t b = 0; b < EQ_BANDS; b++)
        want[b] = b % 3 == 0 ? -9.0 : b % 3 == 1 ? 2.0 : -3.0;
    TEST_EQ(eqd_solve(&d, want, &c), 0);

    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); i++) {
        double f = d.fc[bands[i]], p = 0.0;

        for (size_t t = 0; t < LEN; t++)
            buf[t] = sin(6.28318530717958647692 * f * (double)t / RATE);
        eq_reset(&s);
        eq_process(&c, &s, buf, LEN);
        for (size_t t = LEN - TAIL; t < LEN; t++)
            p += buf[t] * buf[t];
        /* A unit sine has mean power 1/2. */
        TEST_NEAR(10.0 * log10(2.0 * p / TAIL), eqd_cascade_db(&c, f, RATE), 0.05);
        TEST_NEAR(eqd_cascade_db(&c, f, RATE), want[bands[i]], 0.1);
    }
}

int main(void) {
    test_init();
    test_peak();
    test_overlap();
    test_solve();
    test_solve_rejects();
    test_matches_biquad();
    return test_failures();
}
