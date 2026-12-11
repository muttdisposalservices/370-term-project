/* EQ design: band gains in dB -> the 19 peaking biquads audiod runs
 * (biquad.h, ARCHIVE.md/ProposedStructure.md §3, §4). Graded analysis: all ours.
 *
 * One peaking filter per band (RBJ "Audio EQ Cookbook" peaking EQ), centred
 * on the band's geometric centre: sqrt(lo * hi) of the xfer.h edges, so
 * 112 Hz - 7.2 kHz. Every filter has the same Q, EQD_Q: a half-octave
 * bandwidth, 1.5 times the band spacing. Narrower filters (Q 4.32, one band
 * wide) leave dips between centres: a constant -12 dB target reads -9.8 dB
 * at the band edges, against -11.4 dB here.
 *
 * Neighbouring filters overlap, so a filter's gain isn't its band's gain:
 * every filter at +6 dB reads +9.6 to +13.3 dB at the centres with this Q
 * (+7.9 to +9.8 dB with Q 4.32). eqd_solve therefore solves for the filter
 * gains:
 *   M[i][j] = dB response of filter j (at EQD_REF_DB) at centre i / EQD_REF_DB
 *   M g = want,
 * then designs g, measures the error at the centres and solves once more
 * for a correction (the dB response is close to, not exactly, linear in the
 * filter gain). Measured over random targets in [-12, +3] dB: about 0.05 dB
 * of error at the centres, and 0.6 dB for bands alternating -12 / +3.
 *
 * M depends only on the rate, so eqd_init factors it once (LU, partial
 * pivoting). No allocation, no syscalls. */
#ifndef EQDESIGN_H
#define EQDESIGN_H

#include <stddef.h>

#include "biquad.h"

#define EQD_BW_OCT        0.5  /* filter bandwidth, octaves */
#define EQD_REF_DB        6.0  /* filter gain M is measured at */
#define EQD_MAX_FILTER_DB 24.0 /* a solved filter gain beyond this is refused */

struct eq_design {
    double rate;
    double q;
    double fc[EQ_BANDS];             /* band centres, Hz */
    double lu[EQ_BANDS][EQ_BANDS];   /* LU factors of M, row-swapped by piv */
    size_t piv[EQ_BANDS];
};

/* rate in Hz: finite, with the 8 kHz band edge at or below rate / 2.
 * Returns 0 or -EINVAL. */
int eqd_init(struct eq_design *d, double rate);

/* RBJ peaking filter, normalised to a0 = 1. gain_db 0 gives b = a: unity. */
void eqd_peak(struct biquad_coef *k, double f0, double q, double gain_db, double rate);

/* Magnitude response in dB of one biquad / the whole cascade at f Hz. */
double eqd_resp_db(const struct biquad_coef *k, double f, double rate);
double eqd_cascade_db(const struct eq_coefs *c, double f, double rate);

/* Coefficients whose cascade reads want_db[b] at each band centre.
 * Returns 0 with *out filled; -EINVAL if a target isn't finite; -ERANGE if
 * a solved filter gain is past EQD_MAX_FILTER_DB or the result fails
 * eq_coefs_valid. *out is untouched on failure. */
int eqd_solve(const struct eq_design *d, const double want_db[EQ_BANDS],
              struct eq_coefs *out);

#endif
