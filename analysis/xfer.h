/* Transfer function H(f) = System / Source, reduced to the EQ's 19
 * third-octave bands (ARCHIVE.md/ProposedStructure.md §3, §4, §7.1). This is graded
 * analysis: all ours, on our own FFT (ARCHIVE.md/plan.md F5).
 *
 * The caller passes time-aligned windows: System over the newest n frames
 * and Source delayed by the measured delay (GCC-PHAT, gccphat.h). Comparing
 * the same span instead biases the cross spectrum by the Hann window's
 * autocorrelation rho(d / n): coherence reads rho^2 (0.75 at 50 ms, 0.32 at
 * 100 ms for n = 32768) and |H| reads rho low.
 *
 * Each update Hann-windows both channels, transforms them, and smooths
 * per bin across updates (S = (1 - alpha) S + alpha * this window; the
 * first update after a reset seeds S):
 *   Sxy = Y * conj(X) (complex), Sxx = |X|^2, Syy = |Y|^2.
 * The complex Sxy must be averaged before any magnitude or band step: the
 * phase of noise uncorrelated with Source varies from window to window and
 * averages out, while H * Sxx keeps its phase.
 *
 * The estimator is H1 = Sxy / Sxx, which is unbiased for noise on the
 * output (the mic), the noise this system has. Per band b, with C_k =
 * |Sxy_k|^2 / Sxx_k the coherent mic power in bin k:
 *   gain_db[b] = 10 log10(sum C_k / sum Sxx_k)
 *     the Source-power-weighted mean of |H1|^2 over the band;
 *   coh[b] = sum C_k / sum Syy_k
 *     the share of the band's mic power that Source explains linearly.
 * A band with no coherent power (or no Source power) reports gain 0 dB and
 * coherence 0: coherence 0 means "don't trust".
 *
 * Bands: edges 100 * 2^(b/3) Hz for b = 0..19, the top edge capped at the
 * 8 kHz end of the trusted band, so the 19 bands tile 100 Hz - 8 kHz
 * (centres 112 Hz - 7.2 kHz). Bands are half-open in frequency; the last
 * includes 8 kHz.
 *
 * gain_db is absolute: it still holds the mic's response and the preamp
 * gain. Removing those is the EQ solver's job (eqsolve.h). The applied EQ
 * never shows up: analyzerd passes Source through it before this sees it.
 *
 * Everything is allocated by xfer_init; xfer_update never allocates and
 * makes no syscalls. One struct xfer is for one thread at a time. */
#ifndef XFER_H
#define XFER_H

#include <complex.h>
#include <stddef.h>

#include "fft.h"

#define XFER_BANDS 19
#define XFER_LO_HZ 100.0
#define XFER_HI_HZ 8000.0

struct xfer_est {
    double gain_db[XFER_BANDS]; /* band |H|^2 in dB, absolute */
    double coh[XFER_BANDS];     /* band coherence, [0, 1] */
    double coherence;           /* mean in-band per-bin magnitude-squared
                                 * coherence, [0, 1] (as gcc_est's) */
};

/* A zeroed struct is freed. Fields are private, except band_lo/band_hi,
 * which tests read. */
struct xfer {
    size_t n, nbins;
    size_t lo, hi;                 /* in-band bins, inclusive */
    size_t band_lo[XFER_BANDS];    /* per-band bins, inclusive */
    size_t band_hi[XFER_BANDS];
    double alpha;
    int primed;                    /* smoothed state holds at least one window */
    struct fft f;
    double *win;                   /* Hann, n */
    double *xs, *ys;               /* windowed Source / System, n each */
    double complex *X, *Y, *sxy;   /* nbins each */
    double *sxx, *syy;
};

/* n: window length, a power of two >= 4. alpha: smoothing weight of the
 * newest window, in (0, 1]. rate in Hz, with XFER_HI_HZ <= rate / 2, and
 * every band must hold at least one bin. Returns 0, -EINVAL or -ENOMEM. On
 * failure *x is left zeroed, so xfer_free is still safe. */
int xfer_init(struct xfer *x, size_t n, double alpha, double rate);

/* Frees everything and zeroes *x. Safe on a zeroed or freed struct, or NULL. */
void xfer_free(struct xfer *x);

/* Drops the smoothed state: the next update seeds it again. */
void xfer_reset(struct xfer *x);

/* src, sys: n samples each, oldest first, stride floats apart (2 for the
 * interleaved analysis window). The caller aligns them: sys[j] and src[j]
 * should be the same moment of the programme, src taken d frames earlier.
 * Returns 0 with *out filled, or -ERANGE if the input or the smoothed state
 * isn't finite: the state is reset (so a NaN can't poison later windows)
 * and *out is untouched. */
int xfer_update(struct xfer *x, const float *src, const float *sys,
                size_t stride, struct xfer_est *out);

#endif
