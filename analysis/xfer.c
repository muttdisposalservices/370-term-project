/* Transfer function H(f) in third-octave bands (xfer.h). */
#include "xfer.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "biquad.h"

#define TWO_PI 6.28318530717958647692

_Static_assert(XFER_BANDS == EQ_BANDS, "one H band per EQ biquad");

static int pow2(size_t n) {
    return n >= 4 && (n & (n - 1)) == 0;
}

int xfer_init(struct xfer *x, size_t n, double alpha, double rate) {
    int r;

    if (!x)
        return -EINVAL;
    memset(x, 0, sizeof(*x));
    if (!pow2(n) || !isfinite(alpha) || alpha <= 0.0 || alpha > 1.0 ||
        !isfinite(rate) || rate <= 0.0 || XFER_HI_HZ > rate / 2.0)
        return -EINVAL;

    size_t nbins = n / 2 + 1;
    double bin_hz = rate / (double)n;

    /* Band b starts at the first bin at or above its lower edge and ends
     * just below the next band's start; the last ends at 8 kHz. */
    for (size_t b = 0; b < XFER_BANDS; b++) {
        double lo = ceil(XFER_LO_HZ * pow(2.0, (double)b / 3.0) / bin_hz);
        double hi = b + 1 < XFER_BANDS
                        ? ceil(XFER_LO_HZ * pow(2.0, (double)(b + 1) / 3.0) / bin_hz) - 1.0
                        : floor(XFER_HI_HZ / bin_hz);

        if (hi > (double)(nbins - 1))
            hi = (double)(nbins - 1);
        if (lo > hi) {
            memset(x, 0, sizeof(*x));
            return -EINVAL;
        }
        x->band_lo[b] = (size_t)lo;
        x->band_hi[b] = (size_t)hi;
    }

    r = fft_init(&x->f, n);
    if (r < 0) {
        memset(x, 0, sizeof(*x));
        return r;
    }

    x->win = malloc(n * sizeof(*x->win));
    x->xs = malloc(n * sizeof(*x->xs));
    x->ys = malloc(n * sizeof(*x->ys));
    x->X = malloc(nbins * sizeof(*x->X));
    x->Y = malloc(nbins * sizeof(*x->Y));
    x->sxy = malloc(nbins * sizeof(*x->sxy));
    x->sxx = malloc(nbins * sizeof(*x->sxx));
    x->syy = malloc(nbins * sizeof(*x->syy));
    if (!x->win || !x->xs || !x->ys || !x->X || !x->Y || !x->sxy || !x->sxx ||
        !x->syy) {
        xfer_free(x);
        return -ENOMEM;
    }

    x->n = n;
    x->nbins = nbins;
    x->lo = x->band_lo[0];
    x->hi = x->band_hi[XFER_BANDS - 1];
    x->alpha = alpha;

    /* Periodic Hann, as gccphat. */
    for (size_t j = 0; j < n; j++)
        x->win[j] = 0.5 - 0.5 * cos(TWO_PI * (double)j / (double)n);
    return 0;
}

void xfer_free(struct xfer *x) {
    if (!x)
        return;
    fft_free(&x->f);
    free(x->win);
    free(x->xs);
    free(x->ys);
    free(x->X);
    free(x->Y);
    free(x->sxy);
    free(x->sxx);
    free(x->syy);
    memset(x, 0, sizeof(*x));
}

void xfer_reset(struct xfer *x) {
    x->primed = 0;
}

/* Coherent mic power in bin k: |Sxy|^2 / Sxx. Cauchy-Schwarz holds for
 * the weighted sums, so it never exceeds Syy. */
static double coherent(const struct xfer *x, size_t k) {
    double complex s = x->sxy[k];
    double m2 = creal(s) * creal(s) + cimag(s) * cimag(s);

    return x->sxx[k] > 0.0 ? m2 / x->sxx[k] : 0.0;
}

int xfer_update(struct xfer *x, const float *src, const float *sys,
                size_t stride, struct xfer_est *out) {
    const size_t n = x->n;
    const double a = x->alpha, b = 1.0 - x->alpha;
    struct xfer_est e;
    double acc = 0.0, coh = 0.0;
    size_t coh_bins = 0;

    for (size_t j = 0; j < n; j++) {
        x->xs[j] = x->win[j] * (double)src[j * stride];
        x->ys[j] = x->win[j] * (double)sys[j * stride];
    }
    fft_forward(&x->f, x->xs, x->X);
    fft_forward(&x->f, x->ys, x->Y);

    /* Only the band is ever read, so only it is smoothed. */
    for (size_t k = x->lo; k <= x->hi; k++) {
        double complex X = x->X[k], Y = x->Y[k];
        double complex cxy = Y * conj(X);
        double pxx = creal(X) * creal(X) + cimag(X) * cimag(X);
        double pyy = creal(Y) * creal(Y) + cimag(Y) * cimag(Y);

        if (x->primed) {
            x->sxy[k] = b * x->sxy[k] + a * cxy;
            x->sxx[k] = b * x->sxx[k] + a * pxx;
            x->syy[k] = b * x->syy[k] + a * pyy;
        } else {
            x->sxy[k] = cxy;
            x->sxx[k] = pxx;
            x->syy[k] = pyy;
        }
        acc += x->sxx[k] + x->syy[k] + creal(x->sxy[k]) + cimag(x->sxy[k]);
    }
    if (!isfinite(acc)) {
        xfer_reset(x);
        return -ERANGE;
    }
    x->primed = 1;

    for (size_t k = x->lo; k <= x->hi; k++) {
        double p = x->sxx[k] * x->syy[k];

        if (p > 0.0) {
            coh += coherent(x, k) / x->syy[k];
            coh_bins++;
        }
    }
    e.coherence = coh_bins ? coh / (double)coh_bins : 0.0;

    for (size_t bd = 0; bd < XFER_BANDS; bd++) {
        double c = 0.0, sx = 0.0, sy = 0.0;

        for (size_t k = x->band_lo[bd]; k <= x->band_hi[bd]; k++) {
            c += coherent(x, k);
            sx += x->sxx[k];
            sy += x->syy[k];
        }
        if (c > 0.0 && sx > 0.0 && sy > 0.0) {
            e.gain_db[bd] = 10.0 * log10(c / sx);
            e.coh[bd] = c / sy;
        } else {
            e.gain_db[bd] = 0.0;
            e.coh[bd] = 0.0;
        }
        if (!isfinite(e.gain_db[bd]) || !isfinite(e.coh[bd])) {
            xfer_reset(x);
            return -ERANGE;
        }
    }
    if (!isfinite(e.coherence)) {
        xfer_reset(x);
        return -ERANGE;
    }
    *out = e;
    return 0;
}
