/* EQ solver: H(f) -> band gains (eqsolve.h). */
#include "eqsolve.h"

#include <math.h>
#include <string.h>

static double clamp(double v, double lo, double hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

enum eqs_result eqs_step(const struct xfer_est *h, unsigned long updates,
                         const double mic_db[XFER_BANDS],
                         const double cur_db[XFER_BANDS],
                         double next_db[XFER_BANDS]) {
    int trusted[XFER_BANDS];
    unsigned n = 0;
    double w = 0.0, m = 0.0;
    int moved = 0;

    memcpy(next_db, cur_db, XFER_BANDS * sizeof(*next_db));
    if (updates < EQS_MIN_UPDATES)
        return EQS_WARMING_UP;

    for (size_t b = 0; b < XFER_BANDS; b++) {
        double r = h->gain_db[b] - mic_db[b];

        trusted[b] = h->coh[b] >= EQS_COH_MIN && h->coh[b] <= 1.0 && isfinite(r);
        if (trusted[b]) {
            n++;
            w += h->coh[b];
            m += h->coh[b] * r;
        }
    }
    if (n < EQS_MIN_BANDS)
        return EQS_TOO_FEW_BANDS;
    m /= w;

    for (size_t b = 0; b < XFER_BANDS; b++) {
        double t, d;

        if (!trusted[b])
            continue;
        t = clamp(-(h->gain_db[b] - mic_db[b] - m), EQS_CUT_MAX_DB, EQS_BOOST_MAX_DB);
        d = t - cur_db[b];
        if (fabs(d) < EQS_DEADBAND_DB)
            continue;
        next_db[b] = cur_db[b] + clamp(d, -EQS_STEP_DB, EQS_STEP_DB);
        moved = 1;
    }
    return moved ? EQS_MOVED : EQS_SETTLED;
}

const char *eqs_result_str(enum eqs_result r) {
    switch (r) {
    case EQS_WARMING_UP:    return "warming up";
    case EQS_TOO_FEW_BANDS: return "too few coherent bands";
    case EQS_SETTLED:       return "settled";
    case EQS_MOVED:         return "adjusting";
    }
    return "?";
}
