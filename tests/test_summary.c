/* analyzerd's 1 Hz summary and storage payload v1 (analysis/summary.c). */
#include "test.h"
#include "../analysis/summary.h"

#include <stdint.h>
#include <string.h>

#define RATE 96000.0

static float getf32(const uint8_t *p) {
    uint32_t u = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
                 (uint32_t)p[3] << 24;
    float f;

    memcpy(&f, &u, sizeof(f));
    return f;
}

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | p[1] << 8);
}

static void fill(float *b, size_t n, float l, float r) {
    for (size_t i = 0; i < n; i++) {
        b[2 * i] = l;
        b[2 * i + 1] = r;
    }
}

static void test_constant_levels(void) {
    static float b[2 * 256];
    struct summary s;
    uint8_t buf[SUMMARY_V1_LEN];
    double rms = -1.0;

    summary_reset(&s);
    fill(b, 256, 0.5f, -0.5f);
    summary_add_levels(&s, b, 256, &rms);
    TEST_NEAR(rms, 0.5, 1e-12);
    TEST_EQ(summary_encode(&s, 0, 0, RATE, buf), SUMMARY_V1_LEN);
    TEST_NEAR(getf32(buf + 24), 0.5, 1e-7); /* src rms */
    TEST_NEAR(getf32(buf + 28), 0.5, 1e-7); /* src peak */
    TEST_NEAR(getf32(buf + 32), 0.5, 1e-7); /* sys rms */
    TEST_NEAR(getf32(buf + 36), 0.5, 1e-7); /* sys peak, |x| */

    /* n == 0 and a NULL out are fine. */
    rms = -1.0;
    summary_add_levels(&s, b, 0, &rms);
    TEST_EQ(rms, 0.0);
    summary_add_levels(&s, b, 1, NULL);
}

/* RMS is the power average over every frame of the second, not the mean
 * of per-hop RMS values; the hop's own RMS is reported per hop. */
static void test_power_average(void) {
    static float a[2 * 1000], b[2 * 1000];
    struct summary s;
    uint8_t buf[SUMMARY_V1_LEN];
    double r1, r2;

    summary_reset(&s);
    fill(a, 1000, 0.5f, 0.0f);
    fill(b, 1000, 0.1f, 0.2f);
    summary_add_levels(&s, a, 1000, &r1);
    summary_add_levels(&s, b, 1000, &r2);
    TEST_NEAR(r1, 0.5, 1e-7);
    TEST_NEAR(r2, 0.1, 1e-7);
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_EQ(get16(buf + 2), 2u); /* hops */
    TEST_NEAR(getf32(buf + 24), sqrt((0.25 + 0.01) / 2.0), 1e-6);
    TEST_NEAR(getf32(buf + 28), 0.5, 1e-7);
    TEST_NEAR(getf32(buf + 32), sqrt(0.04 / 2.0), 1e-6);
    TEST_NEAR(getf32(buf + 36), 0.2, 1e-7);
    TEST_EQ(buf[56], 0xD0); /* 2000 frames = 0x07D0 */
    TEST_EQ(buf[57], 0x07);
}

/* No estimate: delay and coherence are NaN and levels with no frames are 0.
 * With estimates: delay is the last, coherence the mean of the aligned
 * values added with summary_add_coherence. A delay estimate's own
 * (same-span) coherence is not logged. */
static void test_estimates(void) {
    struct summary s;
    uint8_t buf[SUMMARY_V1_LEN];
    struct gcc_est e1 = { .delay_frames = 480.0, .peak = 0.9, .coherence = 0.5 };
    struct gcc_est e2 = { .delay_frames = 960.0, .peak = 0.9, .coherence = 0.7 };

    summary_reset(&s);
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_EQ(get16(buf + 4), 0u);
    TEST_CHECK(isnan(getf32(buf + 40)));
    TEST_CHECK(isnan(getf32(buf + 44)));
    TEST_EQ(getf32(buf + 24), 0.0f);
    TEST_EQ(getf32(buf + 32), 0.0f);

    summary_add_estimate(&s, &e1);
    summary_add_estimate(&s, &e2);
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_EQ(get16(buf + 4), 2u);
    TEST_NEAR(getf32(buf + 40), 10.0, 1e-6); /* 960 frames at 96 kHz */
    TEST_CHECK(isnan(getf32(buf + 44)));     /* no aligned estimate yet */

    summary_add_coherence(&s, 0.5);
    summary_add_coherence(&s, 0.7);
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_NEAR(getf32(buf + 44), 0.6, 1e-6);

    /* Coherence without a delay estimate: delay NaN, coherence logged. */
    summary_reset(&s);
    summary_add_coherence(&s, 0.9);
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_EQ(get16(buf + 4), 0u);
    TEST_CHECK(isnan(getf32(buf + 40)));
    TEST_NEAR(getf32(buf + 44), 0.9, 1e-6);
}

static void test_counters_and_reset(void) {
    struct summary s;
    uint8_t buf[SUMMARY_V1_LEN], zero[SUMMARY_V1_LEN];
    struct gcc_est e = { .delay_frames = 1.0, .peak = 1.0, .coherence = 1.0 };
    static float b[2 * 4];

    summary_reset(&s);
    summary_encode(&s, 0, 0, RATE, zero);

    summary_add_drop(&s, 5);
    summary_add_drop(&s, 7);
    summary_add_reset(&s);
    summary_add_reset(&s);
    summary_add_reset(&s);
    fill(b, 4, 0.25f, 0.25f);
    summary_add_levels(&s, b, 4, NULL);
    summary_add_estimate(&s, &e);
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_EQ(get16(buf + 6), 3u);
    TEST_EQ(buf[48], 12u);
    TEST_CHECK(memcmp(buf, zero, sizeof(buf)) != 0);

    summary_reset(&s);
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_EQ(memcmp(buf, zero, sizeof(buf)), 0);

    /* u16 counts saturate instead of wrapping. */
    s.hops = 70000;
    s.resets = 65536;
    summary_encode(&s, 0, 0, RATE, buf);
    TEST_EQ(get16(buf + 2), 0xFFFFu);
    TEST_EQ(get16(buf + 6), 0xFFFFu);
}

/* Byte-exact layout. Every value is exact in binary32. */
static void test_encode_exact(void) {
    static const uint8_t want[SUMMARY_V1_LEN] = {
        0x01, 0x00,                                     /* version 1 */
        0x01, 0x00,                                     /* hops 1 */
        0x01, 0x00,                                     /* valid_hops 1 */
        0x02, 0x00,                                     /* resets 2 */
        0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, /* realtime_ns */
        0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, /* monotonic_ns */
        0x00, 0x00, 0x00, 0x3F,                         /* src_rms 0.5 */
        0x00, 0x00, 0x00, 0x3F,                         /* src_peak 0.5 */
        0x00, 0x00, 0x80, 0x3E,                         /* sys_rms 0.25 */
        0x00, 0x00, 0x80, 0x3E,                         /* sys_peak 0.25 */
        0x00, 0x00, 0x80, 0x3F,                         /* delay_ms 1.0 */
        0x00, 0x00, 0x40, 0x3F,                         /* coherence 0.75 */
        0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* dropped 12 */
        0x02, 0x00, 0x00, 0x00,                         /* frames 2 */
    };
    static const float b[4] = { 0.5f, -0.25f, -0.5f, 0.25f };
    struct gcc_est e = { .delay_frames = 96.0, .peak = 0.9, .coherence = 0.25 };
    struct summary s;
    uint8_t buf[SUMMARY_V1_LEN + 1];

    memset(buf, 0xAA, sizeof(buf));
    summary_reset(&s);
    summary_add_levels(&s, b, 2, NULL);
    summary_add_estimate(&s, &e);
    summary_add_coherence(&s, 0.75);
    summary_add_drop(&s, 12);
    summary_add_reset(&s);
    summary_add_reset(&s);
    TEST_EQ(summary_encode(&s, 0x0102030405060708ull, 0x1112131415161718ull,
                           RATE, buf), SUMMARY_V1_LEN);
    TEST_EQ(memcmp(buf, want, SUMMARY_V1_LEN), 0);
    TEST_EQ(buf[SUMMARY_V1_LEN], 0xAA); /* nothing past the end */
}

int main(void) {
    test_constant_levels();
    test_power_average();
    test_estimates();
    test_counters_and_reset();
    test_encode_exact();
    return test_failures();
}
