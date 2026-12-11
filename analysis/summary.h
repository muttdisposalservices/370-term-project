/* analyzerd's once-a-second summary and its storage-log payload, v1
 * (ARCHIVE.md/plan.md Mechanism D). analyzerd folds every
 * ring hop into a struct summary, encodes it into one storelog record each
 * second, then resets it.
 *
 * Levels cover only the new frames of each hop, so every frame counts once
 * even though analysis windows overlap. RMS is the power average over all
 * frames in the second; peak is the max |x|. Delay is the last GCC-PHAT
 * estimate of the second (it is already smoothed, gccphat.h). Coherence is
 * the mean over the second's aligned transfer estimates (xfer.h), not
 * GCC-PHAT's same-span value, which reads low at large delays. Each is NaN
 * when the second had none.
 *
 * Payload v1, SUMMARY_V1_LEN bytes, little-endian, written byte by byte:
 *   off 0   u16 version         SUMMARY_V1
 *   off 2   u16 hops            ring hops read (saturates)
 *   off 4   u16 valid_hops      hops with a delay estimate (saturates)
 *   off 6   u16 resets          window/estimator resets (saturates)
 *   off 8   u64 realtime_ns     CLOCK_REALTIME, advisory (no RTC battery, no NTP)
 *   off 16  u64 monotonic_ns    CLOCK_MONOTONIC
 *   off 24  f32 src_rms         linear, full scale 1
 *   off 28  f32 src_peak
 *   off 32  f32 sys_rms
 *   off 36  f32 sys_peak
 *   off 40  f32 delay_ms        NaN = no estimate this second
 *   off 44  f32 coherence       NaN = no aligned estimate this second
 *   off 48  u64 dropped         ring frames dropped this second
 *   off 56  u32 frames          frames covered by the levels (saturates)
 *
 * No allocation, no syscalls. */
#ifndef SUMMARY_H
#define SUMMARY_H

#include <stddef.h>
#include <stdint.h>

#include "gccphat.h"

#define SUMMARY_V1     1u
#define SUMMARY_V1_LEN 60u

/* A zeroed struct is a reset summary. */
struct summary {
    uint64_t hops, valid_hops, coh_hops, resets;
    uint64_t frames, dropped;
    double src_sumsq, sys_sumsq;
    double src_peak, sys_peak;
    double delay_frames;
    double coh_sum;
};

void summary_reset(struct summary *s);

/* Folds n interleaved (Source, System) frames, one hop, into the levels and
 * counts the hop. If src_rms is not NULL it gets this hop's Source RMS
 * (0 for n == 0), for analyzerd's level gate. */
void summary_add_levels(struct summary *s, const float *frames, size_t n,
                        double *src_rms);

/* Counts a hop with a delay estimate and records its delay. e->coherence
 * is not used: see summary_add_coherence. */
void summary_add_estimate(struct summary *s, const struct gcc_est *e);

/* Adds one aligned transfer estimate's coherence (xfer_est.coherence). */
void summary_add_coherence(struct summary *s, double coherence);

void summary_add_drop(struct summary *s, uint64_t frames);
void summary_add_reset(struct summary *s);

/* Writes payload v1 into buf (SUMMARY_V1_LEN bytes). rate (Hz) converts the
 * delay to ms. Returns SUMMARY_V1_LEN. */
uint32_t summary_encode(const struct summary *s, uint64_t realtime_ns,
                        uint64_t monotonic_ns, double rate, uint8_t *buf);

#endif
