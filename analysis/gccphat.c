/* GCC-PHAT delay estimation (gccphat.h). */
#include "gccphat.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TWO_PI 6.28318530717958647692

static int pow2(size_t n) {
    return n >= 4 && (n & (n - 1)) == 0;
}

int gcc_init(struct gcc *g, size_t n, size_t max_lag, double alpha,
             double rate, double band_lo_hz, double band_hi_hz) {
    int r;

    if (!g)
        return -EINVAL;
    memset(g, 0, sizeof(*g));
    if (!pow2(n) || max_lag >= n / 2 || !isfinite(alpha) || alpha <= 0.0 ||
        alpha > 1.0 || !isfinite(rate) || rate <= 0.0 || !isfinite(band_lo_hz) ||
        !isfinite(band_hi_hz) || band_lo_hz < 0.0 || band_lo_hz >= band_hi_hz ||
        band_hi_hz > rate / 2.0)
        return -EINVAL;

    size_t nbins = n / 2 + 1;
    double lo = ceil(band_lo_hz * (double)n / rate);
    double hi = floor(band_hi_hz * (double)n / rate);
    if (hi > (double)(nbins - 1))
        hi = (double)(nbins - 1);
    if (lo > hi)
        return -EINVAL;

    r = fft_init(&g->f, n);
    if (r < 0)
        return r;

    g->win = malloc(n * sizeof(*g->win));
    g->xs = malloc(n * sizeof(*g->xs));
    g->ys = malloc(n * sizeof(*g->ys));
    g->corr = malloc(n * sizeof(*g->corr));
    g->X = malloc(nbins * sizeof(*g->X));
    g->Y = malloc(nbins * sizeof(*g->Y));
    g->sxy = malloc(nbins * sizeof(*g->sxy));
    g->sxx = malloc(nbins * sizeof(*g->sxx));
    g->syy = malloc(nbins * sizeof(*g->syy));
    g->phat = calloc(nbins, sizeof(*g->phat)); /* out-of-band bins stay 0 */
    if (!g->win || !g->xs || !g->ys || !g->corr || !g->X || !g->Y || !g->sxy ||
        !g->sxx || !g->syy || !g->phat) {
        gcc_free(g);
        return -ENOMEM;
    }

    g->n = n;
    g->nbins = nbins;
    g->max_lag = max_lag;
    g->lo = (size_t)lo;
    g->hi = (size_t)hi;
    g->alpha = alpha;

    /* Periodic Hann. */
    for (size_t j = 0; j < n; j++)
        g->win[j] = 0.5 - 0.5 * cos(TWO_PI * (double)j / (double)n);

    /* fft_inverse expands bins 1..n/2-1 twice (conjugate symmetry) and bins
     * 0 and n/2 once, each scaled by 1/n. */
    double w = 0.0;
    for (size_t k = g->lo; k <= g->hi; k++)
        w += (k == 0 || k == n / 2) ? 1.0 : 2.0;
    g->norm = w / (double)n;
    return 0;
}

void gcc_free(struct gcc *g) {
    if (!g)
        return;
    fft_free(&g->f);
    free(g->win);
    free(g->xs);
    free(g->ys);
    free(g->corr);
    free(g->X);
    free(g->Y);
    free(g->sxy);
    free(g->sxx);
    free(g->syy);
    free(g->phat);
    memset(g, 0, sizeof(*g));
}

void gcc_reset(struct gcc *g) {
    g->primed = 0;
}

int gcc_update(struct gcc *g, const float *frames, struct gcc_est *out) {
    const size_t n = g->n;
    const double a = g->alpha, b = 1.0 - g->alpha;
    double acc = 0.0, coh = 0.0;
    size_t coh_bins = 0;

    for (size_t j = 0; j < n; j++) {
        g->xs[j] = g->win[j] * (double)frames[2 * j];
        g->ys[j] = g->win[j] * (double)frames[2 * j + 1];
    }
    fft_forward(&g->f, g->xs, g->X);
    fft_forward(&g->f, g->ys, g->Y);

    /* Only the trusted band is ever read, so only it is smoothed. */
    for (size_t k = g->lo; k <= g->hi; k++) {
        double complex x = g->X[k], y = g->Y[k];
        double complex cxy = y * conj(x);
        double pxx = creal(x) * creal(x) + cimag(x) * cimag(x);
        double pyy = creal(y) * creal(y) + cimag(y) * cimag(y);

        if (g->primed) {
            g->sxy[k] = b * g->sxy[k] + a * cxy;
            g->sxx[k] = b * g->sxx[k] + a * pxx;
            g->syy[k] = b * g->syy[k] + a * pyy;
        } else {
            g->sxy[k] = cxy;
            g->sxx[k] = pxx;
            g->syy[k] = pyy;
        }
        acc += g->sxx[k] + g->syy[k] + creal(g->sxy[k]) + cimag(g->sxy[k]);
    }
    if (!isfinite(acc)) {
        gcc_reset(g);
        return -ERANGE;
    }
    g->primed = 1;

    for (size_t k = g->lo; k <= g->hi; k++) {
        double m = cabs(g->sxy[k]);
        double p = g->sxx[k] * g->syy[k];

        g->phat[k] = m > 0.0 ? g->sxy[k] / m : 0.0;
        if (p > 0.0) {
            coh += m * m / p;
            coh_bins++;
        }
    }
    fft_inverse(&g->f, g->phat, g->corr);

    size_t best = 0;
    for (size_t t = 1; t <= g->max_lag; t++)
        if (g->corr[t] > g->corr[best])
            best = t;

    /* Parabola through the peak and its neighbours (circular: lag -1 is
     * index n - 1). max_lag < n / 2, so best + 1 < n. */
    double y0 = g->corr[best == 0 ? n - 1 : best - 1];
    double y1 = g->corr[best];
    double y2 = g->corr[best + 1];
    double den = y0 - 2.0 * y1 + y2, off = 0.0;
    if (den < 0.0) {
        off = 0.5 * (y0 - y2) / den;
        if (off > 0.5)
            off = 0.5;
        else if (off < -0.5)
            off = -0.5;
    }

    struct gcc_est e = {
        .delay_frames = (double)best + off,
        .peak = y1 / g->norm,
        .coherence = coh_bins ? coh / (double)coh_bins : 0.0,
    };
    if (!isfinite(e.delay_frames) || !isfinite(e.peak) || !isfinite(e.coherence)) {
        gcc_reset(g);
        return -ERANGE;
    }
    *out = e;
    return 0;
}
