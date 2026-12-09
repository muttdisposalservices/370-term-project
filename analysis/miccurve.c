/* Mic response table (miccurve.h). Band centres 112 Hz - 7.2 kHz.
 *
 * Digitised from Audio-Technica's published AT2020 frequency-response plot
 * ("12 in or more on axis"): the curve's centreline was read per pixel
 * column (3.5 px/dB, so about +/-0.3 dB), averaged over each band's
 * third-octave on a log axis, and set to 0 dB at 1 kHz. The level does not
 * matter (the solver removes it); the shape is a ~3 dB low-end rolloff and
 * a ~+1.5 dB presence rise. A published curve, not this mic's own. */
#include "miccurve.h"

const char mic_curve_model[] = "Audio-Technica AT2020 (published response)";

const double mic_curve_db[XFER_BANDS] = {
    -3.0, -2.2, -1.4, -1.1, -0.9, -0.5, -0.5, -0.1, -0.1, 0.0, /* 112-898 Hz */
    0.1,  0.3,  0.6,  0.8,  0.8,  0.2,  0.6,  1.2,  1.5,       /* 1.1-7.2 kHz */
};
