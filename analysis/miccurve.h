/* The measurement mic's response per EQ band, in dB (ProposedStructure.md
 * §7.1). The EQ solver subtracts it from H(f), so the mic's own colouring
 * isn't "corrected" into the room. Only its shape matters: the solver
 * removes the level.
 *
 * Mic: Audio-Technica AT2020 (may change; ShortPlan.md). The table is all
 * zero, i.e. the mic is treated as flat, until its values are taken from the
 * published response or measured. Changing mic is a change to miccurve.c
 * only. */
#ifndef MICCURVE_H
#define MICCURVE_H

#include "xfer.h"

extern const char mic_curve_model[];
extern const double mic_curve_db[XFER_BANDS];

#endif
