// SPDX-License-Identifier: MIT
// One spectrum on Linux, put back together from the M33's messages. Every part of the program that
// uses a spectrum (receiving it now, checking and saving it next, the model in phase 7) works on
// this struct.
#ifndef SPECTRUM_H
#define SPECTRUM_H

#include <stdint.h>

// For SAMPLES_PER_AXIS: the M33's buffer and FFT size, defined once for both sides.
#include "spectrum_message.h"

// Bins 0 to N/2 per axis, and all the floats of one spectrum (X, Y, Z).
#define SPECTRUM_BINS (SAMPLES_PER_AXIS / 2 + 1)
#define SPECTRUM_FLOATS (3 * SPECTRUM_BINS)

struct spectrum {
    uint32_t spectrum_number;
    float sample_rate_hz;          // measured on the M33; bin k is k x rate / SAMPLES_PER_AXIS
    uint32_t dropped_samples_total;
    uint32_t bad_buffers_total;
    float amplitude_mg[3][SPECTRUM_BINS]; // X, Y, Z, bins 0 to N/2, as spectrum_mg on the M33
};

#endif
