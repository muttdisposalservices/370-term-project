/* EQ solver policy (analysis/eqsolve.c): warm-up, freeze, mic curve, level
 * normalisation, caps, slew and deadband, on hand-built H(f) estimates. */
#include "test.h"
#include "../analysis/eqsolve.h"

#include <string.h>

#define WARM EQS_MIN_UPDATES

static const double g_flat[XFER_BANDS];

static void est(struct xfer_est *e, double level, const double shape[XFER_BANDS],
                double coh) {
    memset(e, 0, sizeof(*e));
    for (size_t b = 0; b < XFER_BANDS; b++) {
        e->gain_db[b] = level + (shape ? shape[b] : 0.0);
        e->coh[b] = coh;
    }
    e->coherence = coh;
}

/* Calls eqs_step until it stops moving (at most max calls), feeding each
 * result back as the applied gains. Returns the last result. */
static enum eqs_result settle(const struct xfer_est *e, const double mic[XFER_BANDS],
                              double cur[XFER_BANDS], int max) {
    enum eqs_result r = EQS_MOVED;
    double next[XFER_BANDS];

    for (int i = 0; i < max && r == EQS_MOVED; i++) {
        r = eqs_step(e, WARM, mic, cur, next);
        memcpy(cur, next, sizeof next);
    }
    return r;
}

static void test_warmup(void) {
    struct xfer_est e;
    double shape[XFER_BANDS] = {0}, cur[XFER_BANDS], next[XFER_BANDS];

    shape[4] = 6.0;
    for (size_t b = 0; b < XFER_BANDS; b++)
        cur[b] = -0.5 * (double)b / 4.0;
    est(&e, -20.0, shape, 1.0); /* a single window reads coherence 1 */
    TEST_EQ(eqs_step(&e, WARM - 1, g_flat, cur, next), EQS_WARMING_UP);
    TEST_EQ(memcmp(next, cur, sizeof next), 0);
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_MOVED);
}

static void test_min_bands(void) {
    struct xfer_est e;
    double shape[XFER_BANDS] = {0}, cur[XFER_BANDS] = {0}, next[XFER_BANDS];

    shape[0] = 5.0;
    est(&e, -20.0, shape, 0.9);
    for (size_t b = EQS_MIN_BANDS - 1; b < XFER_BANDS; b++)
        e.coh[b] = EQS_COH_MIN - 0.01;
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_TOO_FEW_BANDS);
    TEST_EQ(memcmp(next, cur, sizeof next), 0);

    e.coh[EQS_MIN_BANDS - 1] = EQS_COH_MIN; /* the gate is inclusive */
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_MOVED);
}

/* Only the shape is corrected: the same shape at any level settles on the
 * same gains, -(shape - mean), to within the deadband. */
static void test_level(void) {
    static const double levels[] = {-26.0, 0.0, 10.0};
    double shape[XFER_BANDS], mean = 0.0, first[XFER_BANDS];

    for (size_t b = 0; b < XFER_BANDS; b++) {
        shape[b] = 2.0 * sin((double)b);
        mean += shape[b] / XFER_BANDS;
    }
    for (size_t i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
        struct xfer_est e;
        double cur[XFER_BANDS] = {0};

        est(&e, levels[i], shape, 0.9);
        TEST_EQ(settle(&e, g_flat, cur, 20), EQS_SETTLED);
        for (size_t b = 0; b < XFER_BANDS; b++)
            TEST_CHECK(fabs(cur[b] + (shape[b] - mean)) < EQS_DEADBAND_DB);
        if (i == 0)
            memcpy(first, cur, sizeof cur);
        else
            for (size_t b = 0; b < XFER_BANDS; b++)
                TEST_NEAR(cur[b], first[b], 1e-9);
    }
}

/* A response that is all mic needs no correction. */
static void test_mic_curve(void) {
    struct xfer_est e;
    double mic[XFER_BANDS], cur[XFER_BANDS] = {0}, next[XFER_BANDS];

    for (size_t b = 0; b < XFER_BANDS; b++)
        mic[b] = b < 3 ? -6.0 + 2.0 * (double)b : b > 14 ? 3.0 : 0.0;
    est(&e, -30.0, mic, 0.9);
    TEST_EQ(eqs_step(&e, WARM, mic, cur, next), EQS_SETTLED);
    TEST_EQ(memcmp(next, cur, sizeof next), 0);
}

/* One step moves at most EQS_STEP_DB; a smaller distance is taken whole. */
static void test_step(void) {
    struct xfer_est e;
    double shape[XFER_BANDS] = {0}, cur[XFER_BANDS] = {0}, next[XFER_BANDS];

    shape[3] = 5.0; /* mean 5/19: band 3 wants -4.74, the rest +0.26 */
    est(&e, -20.0, shape, 0.9);
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_MOVED);
    TEST_EQ(next[3], -EQS_STEP_DB);
    for (size_t b = 0; b < XFER_BANDS; b++)
        if (b != 3)
            TEST_NEAR(next[b], 5.0 / 19.0, 1e-12);
}

static void test_caps(void) {
    struct xfer_est e;
    double shape[XFER_BANDS] = {0}, cur[XFER_BANDS] = {0};

    shape[2] = 30.0;
    shape[5] = -30.0;
    est(&e, -20.0, shape, 0.9);
    TEST_EQ(settle(&e, g_flat, cur, 40), EQS_SETTLED);
    TEST_EQ(cur[2], EQS_CUT_MAX_DB);
    TEST_EQ(cur[5], EQS_BOOST_MAX_DB);
    for (size_t b = 0; b < XFER_BANDS; b++)
        TEST_CHECK(cur[b] >= EQS_CUT_MAX_DB && cur[b] <= EQS_BOOST_MAX_DB);
}

/* An incoherent or non-finite band keeps its gain and doesn't pull the
 * level reference. */
static void test_freeze(void) {
    struct xfer_est e;
    double cur[XFER_BANDS] = {0}, next[XFER_BANDS];

    est(&e, -20.0, NULL, 0.9);
    e.gain_db[4] = 20.0;
    e.coh[4] = 0.2;
    e.gain_db[11] = NAN;
    cur[4] = 1.5;
    cur[11] = -2.0;
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_SETTLED);
    TEST_EQ(memcmp(next, cur, sizeof next), 0);

    e.coh[4] = 1.5; /* out of range: not trusted either */
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_SETTLED);
}

/* The level reference is coherence-weighted. */
static void test_weighting(void) {
    struct xfer_est e;
    double cur[XFER_BANDS] = {0}, next[XFER_BANDS];
    const double m = 9.0 * 0.5 * 3.0 / (10.0 * 1.0 + 9.0 * 0.5);

    est(&e, -20.0, NULL, 1.0);
    for (size_t b = 10; b < XFER_BANDS; b++) {
        e.gain_db[b] += 3.0;
        e.coh[b] = 0.5;
    }
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_MOVED);
    TEST_NEAR(next[0], m, 1e-12);
    TEST_NEAR(next[10], -EQS_STEP_DB, 1e-12);
}

static void test_deadband(void) {
    struct xfer_est e;
    double cur[XFER_BANDS] = {0}, next[XFER_BANDS];

    est(&e, -20.0, NULL, 0.9);
    for (size_t b = 0; b < XFER_BANDS; b++)
        cur[b] = b == 6 ? 0.2 : 0.0; /* target 0: 0.2 dB away */
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_SETTLED);
    TEST_EQ(next[6], 0.2);

    cur[6] = 0.3;
    TEST_EQ(eqs_step(&e, WARM, g_flat, cur, next), EQS_MOVED);
    TEST_EQ(next[6], 0.0);
}

static void test_strings(void) {
    TEST_CHECK(strcmp(eqs_result_str(EQS_WARMING_UP), "?") != 0);
    TEST_CHECK(strcmp(eqs_result_str(EQS_TOO_FEW_BANDS), "?") != 0);
    TEST_CHECK(strcmp(eqs_result_str(EQS_SETTLED), "?") != 0);
    TEST_CHECK(strcmp(eqs_result_str(EQS_MOVED), "?") != 0);
}

int main(void) {
    test_warmup();
    test_min_bands();
    test_level();
    test_mic_curve();
    test_step();
    test_caps();
    test_freeze();
    test_weighting();
    test_deadband();
    test_strings();
    return test_failures();
}
