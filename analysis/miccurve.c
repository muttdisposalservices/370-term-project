/* Mic response table (miccurve.h). Band centres 112 Hz - 7.2 kHz. */
#include "miccurve.h"

const char mic_curve_model[] = "Audio-Technica AT2020 (uncalibrated: flat)";

const double mic_curve_db[XFER_BANDS] = {
    0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
    0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
};
