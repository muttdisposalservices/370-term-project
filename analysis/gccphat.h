/* GCC-PHAT delay estimation between Source and System (ARCHIVE.md/ProposedStructure.md
 * §3, §4, §7.1). This is the graded analysis: all ours,
 * on our own FFT (ARCHIVE.md/plan.md F5).
 *
 * Each update takes one window of n interleaved (Source, System) frames,
 * Hann-windows both channels and transforms them. The cross spectrum
 * Sxy = Y * conj(X) and the auto spectra Sxx, Syy are exponentially
 * smoothed across updates (S = (1 - alpha) S + alpha * this window; the
 * first update after a reset seeds S). Smoothing is what makes coherence
 * meaningful: over a single window it is always 1.
 *
 * From the smoothed state:
 *   - PHAT: G = Sxy / |Sxy| inside the trusted band, 0 outside it. Its
 *     inverse transform peaks at the lag by which System trails Source.
 *     Only lags 0..max_lag are searched (the mic can't hear the output
 *     before it is played). Parabolic interpolation gives a sub-frame lag.
 *   - coherence: the mean over in-band bins of |Sxy|^2 / (Sxx * Syy).
 *
 * Known limitation: the two windows cover the same time span, which is
 * what lets the lag be found, but at lag d the cross spectrum is scaled by
 * the Hann window's normalised autocorrelation rho(d / n). This coherence
 * therefore reads about rho^2 when fully averaged: 0.75 at 50 ms and 0.32
 * at 100 ms for n = 32768. With few windows averaged it reads higher, from
 * small-sample bias. analyzerd doesn't log it: the logged coherence comes
 * from xfer.h, which compares System with Source delayed by this lag
 * (§4).
 *
 * Everything is allocated by gcc_init; gcc_update never allocates and
 * makes no syscalls. One struct gcc is for one thread at a time. */
#ifndef GCCPHAT_H
#define GCCPHAT_H

#include <complex.h>
#include <stddef.h>

#include "fft.h"

struct gcc_est {
    double delay_frames; /* System lag behind Source, in frames */
    double peak;         /* PHAT peak height; 1 = perfect in-band match */
    double coherence;    /* mean in-band magnitude-squared coherence, [0, 1] */
};

/* A zeroed struct is freed. Fields are private. */
struct gcc {
    size_t n, nbins, max_lag;
    size_t lo, hi;        /* trusted band, inclusive bin indices */
    double alpha;
    double norm;          /* PHAT peak height for a perfect match */
    int primed;           /* smoothed state holds at least one window */
    struct fft f;
    double *win;          /* Hann, n */
    double *xs, *ys;      /* windowed Source / System, n each */
    double complex *X, *Y;
    double complex *sxy, *phat;
    double *sxx, *syy;
    double *corr;         /* n */
};

/* n: window length, a power of two >= 4. max_lag: largest lag searched,
 * < n / 2. alpha: smoothing weight of the newest window, in (0, 1].
 * rate and the band in Hz, 0 <= band_lo_hz < band_hi_hz <= rate / 2, and
 * the band must hold at least one bin. Returns 0, -EINVAL or -ENOMEM. On
 * failure *g is left zeroed, so gcc_free is still safe. */
int gcc_init(struct gcc *g, size_t n, size_t max_lag, double alpha,
             double rate, double band_lo_hz, double band_hi_hz);

/* Frees everything and zeroes *g. Safe on a zeroed or freed struct, or NULL. */
void gcc_free(struct gcc *g);

/* Drops the smoothed state: the next update seeds it again. */
void gcc_reset(struct gcc *g);

/* frames: n interleaved (Source, System) float32 frames, oldest first.
 * Returns 0 with *out filled, or -ERANGE if the input or the smoothed state
 * isn't finite: the state is reset (so a NaN can't poison later windows)
 * and *out is untouched. */
int gcc_update(struct gcc *g, const float *frames, struct gcc_est *out);

#endif
