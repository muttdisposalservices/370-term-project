/* Once-a-second summary and payload v1 (summary.h). */
#include "summary.h"

#include <math.h>
#include <string.h>

#ifndef __STDC_IEC_559__
#error "payload v1 stores IEEE 754 binary32"
#endif
_Static_assert(sizeof(float) == 4, "payload v1 stores 4-byte floats");

static void put16(uint8_t *p, uint64_t v) {
    if (v > UINT16_MAX)
        v = UINT16_MAX;
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void putf32(uint8_t *p, double v) {
    float f = (float)v;
    uint32_t u;

    memcpy(&u, &f, sizeof(u));
    put32(p, u);
}

void summary_reset(struct summary *s) {
    memset(s, 0, sizeof(*s));
}

void summary_add_levels(struct summary *s, const float *frames, size_t n,
                        double *src_rms) {
    double src_sq = 0.0, sys_sq = 0.0;

    for (size_t i = 0; i < n; i++) {
        double l = (double)frames[2 * i], r = (double)frames[2 * i + 1];

        src_sq += l * l;
        sys_sq += r * r;
        if (fabs(l) > s->src_peak)
            s->src_peak = fabs(l);
        if (fabs(r) > s->sys_peak)
            s->sys_peak = fabs(r);
    }
    s->src_sumsq += src_sq;
    s->sys_sumsq += sys_sq;
    s->frames += n;
    s->hops++;
    if (src_rms)
        *src_rms = n ? sqrt(src_sq / (double)n) : 0.0;
}

void summary_add_estimate(struct summary *s, const struct gcc_est *e) {
    s->valid_hops++;
    s->delay_frames = e->delay_frames;
}

void summary_add_coherence(struct summary *s, double coherence) {
    s->coh_hops++;
    s->coh_sum += coherence;
}

void summary_add_drop(struct summary *s, uint64_t frames) {
    s->dropped += frames;
}

void summary_add_reset(struct summary *s) {
    s->resets++;
}

uint32_t summary_encode(const struct summary *s, uint64_t realtime_ns,
                        uint64_t monotonic_ns, double rate, uint8_t *buf) {
    double f = (double)s->frames;
    int est = s->valid_hops > 0;

    put16(buf + 0, SUMMARY_V1);
    put16(buf + 2, s->hops);
    put16(buf + 4, s->valid_hops);
    put16(buf + 6, s->resets);
    put64(buf + 8, realtime_ns);
    put64(buf + 16, monotonic_ns);
    putf32(buf + 24, s->frames ? sqrt(s->src_sumsq / f) : 0.0);
    putf32(buf + 28, s->src_peak);
    putf32(buf + 32, s->frames ? sqrt(s->sys_sumsq / f) : 0.0);
    putf32(buf + 36, s->sys_peak);
    putf32(buf + 40, est ? s->delay_frames * 1000.0 / rate : NAN);
    putf32(buf + 44, s->coh_hops ? s->coh_sum / (double)s->coh_hops : NAN);
    put64(buf + 48, s->dropped);
    put32(buf + 56, s->frames > UINT32_MAX ? UINT32_MAX : (uint32_t)s->frames);
    return SUMMARY_V1_LEN;
}
