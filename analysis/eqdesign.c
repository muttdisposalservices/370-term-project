/* EQ design: band gains -> peaking biquads (eqdesign.h). */
#include "eqdesign.h"

#include <complex.h>
#include <errno.h>
#include <math.h>
#include <string.h>

#include "xfer.h"

#define TWO_PI 6.28318530717958647692

_Static_assert(XFER_BANDS == EQ_BANDS, "one EQ filter per H band");

void eqd_peak(struct biquad_coef *k, double f0, double q, double gain_db, double rate) {
    double A = pow(10.0, gain_db / 40.0);
    double w = TWO_PI * f0 / rate;
    double al = sin(w) / (2.0 * q);
    double a0 = 1.0 + al / A;

    k->b0 = (1.0 + al * A) / a0;
    k->b1 = -2.0 * cos(w) / a0;
    k->b2 = (1.0 - al * A) / a0;
    k->a1 = k->b1;
    k->a2 = (1.0 - al / A) / a0;
}

double eqd_resp_db(const struct biquad_coef *k, double f, double rate) {
    double complex z1 = cexp(-I * TWO_PI * f / rate);
    double complex num = k->b0 + z1 * (k->b1 + z1 * k->b2);
    double complex den = 1.0 + z1 * (k->a1 + z1 * k->a2);

    return 20.0 * log10(cabs(num) / cabs(den));
}

double eqd_cascade_db(const struct eq_coefs *c, double f, double rate) {
    double db = 0.0;

    for (size_t b = 0; b < EQ_BANDS; b++)
        db += eqd_resp_db(&c->band[b], f, rate);
    return db;
}

/* In-place LU with partial pivoting: row k was swapped with piv[k].
 * Returns 0, or -EDOM if a ever proves singular. */
static int lu_factor(double a[EQ_BANDS][EQ_BANDS], size_t piv[EQ_BANDS]) {
    for (size_t k = 0; k < EQ_BANDS; k++) {
        size_t p = k;

        for (size_t i = k + 1; i < EQ_BANDS; i++)
            if (fabs(a[i][k]) > fabs(a[p][k]))
                p = i;
        if (!(fabs(a[p][k]) > 0.0))
            return -EDOM;
        piv[k] = p;
        if (p != k) {
            for (size_t j = 0; j < EQ_BANDS; j++) {
                double t = a[k][j];
                a[k][j] = a[p][j];
                a[p][j] = t;
            }
        }
        for (size_t i = k + 1; i < EQ_BANDS; i++) {
            a[i][k] /= a[k][k];
            for (size_t j = k + 1; j < EQ_BANDS; j++)
                a[i][j] -= a[i][k] * a[k][j];
        }
    }
    return 0;
}

/* Solves (LU) x = b in place. */
static void lu_solve(const struct eq_design *d, double x[EQ_BANDS]) {
    for (size_t k = 0; k < EQ_BANDS; k++) {
        double t = x[k];
        x[k] = x[d->piv[k]];
        x[d->piv[k]] = t;
    }
    for (size_t i = 0; i < EQ_BANDS; i++)
        for (size_t j = 0; j < i; j++)
            x[i] -= d->lu[i][j] * x[j];
    for (size_t i = EQ_BANDS; i-- > 0;) {
        for (size_t j = i + 1; j < EQ_BANDS; j++)
            x[i] -= d->lu[i][j] * x[j];
        x[i] /= d->lu[i][i];
    }
}

int eqd_init(struct eq_design *d, double rate) {
    struct biquad_coef k;

    if (!d || !isfinite(rate) || rate <= 0.0 || XFER_HI_HZ > rate / 2.0)
        return -EINVAL;
    memset(d, 0, sizeof(*d));
    d->rate = rate;
    d->q = 1.0 / (2.0 * sinh(log(2.0) / 2.0 * EQD_BW_OCT));

    for (size_t b = 0; b < EQ_BANDS; b++) {
        double lo = XFER_LO_HZ * pow(2.0, (double)b / 3.0);
        double hi = b + 1 < EQ_BANDS ? XFER_LO_HZ * pow(2.0, (double)(b + 1) / 3.0)
                                     : XFER_HI_HZ;
        d->fc[b] = sqrt(lo * hi);
    }
    for (size_t j = 0; j < EQ_BANDS; j++) {
        eqd_peak(&k, d->fc[j], d->q, EQD_REF_DB, rate);
        for (size_t i = 0; i < EQ_BANDS; i++)
            d->lu[i][j] = eqd_resp_db(&k, d->fc[i], rate) / EQD_REF_DB;
    }
    if (lu_factor(d->lu, d->piv) < 0) {
        memset(d, 0, sizeof(*d));
        return -EINVAL;
    }
    return 0;
}

static void design(const struct eq_design *d, const double g[EQ_BANDS],
                   struct eq_coefs *c) {
    for (size_t b = 0; b < EQ_BANDS; b++)
        eqd_peak(&c->band[b], d->fc[b], d->q, g[b], d->rate);
}

int eqd_solve(const struct eq_design *d, const double want_db[EQ_BANDS],
              struct eq_coefs *out) {
    struct eq_coefs c;
    double g[EQ_BANDS], e[EQ_BANDS];

    for (size_t b = 0; b < EQ_BANDS; b++) {
        if (!isfinite(want_db[b]))
            return -EINVAL;
        g[b] = want_db[b];
    }
    lu_solve(d, g);
    for (size_t b = 0; b < EQ_BANDS; b++)
        if (!(fabs(g[b]) <= EQD_MAX_FILTER_DB))
            return -ERANGE;

    /* One correction pass for the nonlinearity in the filter gain. */
    design(d, g, &c);
    for (size_t i = 0; i < EQ_BANDS; i++)
        e[i] = want_db[i] - eqd_cascade_db(&c, d->fc[i], d->rate);
    lu_solve(d, e);
    for (size_t b = 0; b < EQ_BANDS; b++) {
        g[b] += e[b];
        if (!(fabs(g[b]) <= EQD_MAX_FILTER_DB))
            return -ERANGE;
    }
    design(d, g, &c);
    if (!eq_coefs_valid(&c))
        return -ERANGE;
    *out = c;
    return 0;
}
