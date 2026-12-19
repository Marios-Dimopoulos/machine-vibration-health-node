// SPDX-License-Identifier: MIT
// The peak check (see peaks.h). Every number and rule here copies the M33's fft.c, so that both
// sides print the same lines for the same spectrum.
#include <stdio.h>
#include <string.h>

#include "peaks.h"

// As on the M33: peaks per axis, and the bins erased on each side of a peak before the next search
// (the Hann window spreads one frequency over about 2 bins each way).
#define N_PEAKS 3
#define PEAK_SPREAD 3

// One peak, as whole numbers, as the M33 prints them.
struct peak {
    int freq_tenths_hz; // in tenths of a Hz
    int amp_mg;
};

// The N_PEAKS strongest frequencies of one axis, strongest first. Searches a copy, because the
// search erases each peak it finds.
static void find_peaks(const float axis_spectrum_mg[SPECTRUM_BINS], float sample_rate_hz,
                       struct peak peaks[N_PEAKS])
{
    float peak_search[SPECTRUM_BINS];
    memcpy(peak_search, axis_spectrum_mg, sizeof(peak_search));

    for (int n = 0; n < N_PEAKS; n++) {
        // The strongest of bins 1 to N/2 - 1 that is left: bin 0 is the removed mean, and bin N/2
        // sits at the edge, fs/2. The strict ">" keeps the first of two equal bins, as the M33's
        // arm_max_f32() does.
        int bin = 1;
        for (int k = 2; k < SPECTRUM_BINS - 1; k++) {
            if (peak_search[k] > peak_search[bin]) {
                bin = k;
            }
        }
        float max_mg = peak_search[bin];

        // Bin k is the frequency k x fs / N. The same expression as on the M33, in float, so the
        // rounding comes out the same.
        peaks[n].freq_tenths_hz = (int)(bin * sample_rate_hz / SAMPLES_PER_AXIS * 10.0f + 0.5f);
        peaks[n].amp_mg = (int)(max_mg + 0.5f);

        // Erase this peak's hill, so the next search finds a different one.
        for (int k = bin - PEAK_SPREAD; k <= bin + PEAK_SPREAD; k++) {
            if (k >= 1 && k < SPECTRUM_BINS - 1) {
                peak_search[k] = 0.0f;
            }
        }
    }
}

void print_peaks(const struct spectrum *spectrum)
{
    const char axis_names[3] = { 'X', 'Y', 'Z' };

    for (int axis = 0; axis < 3; axis++) {
        struct peak peaks[N_PEAKS];
        find_peaks(spectrum->amplitude_mg[axis], spectrum->sample_rate_hz, peaks);

        // The M33's format, character for character.
        printf("  %c:", axis_names[axis]);
        for (int n = 0; n < N_PEAKS; n++) {
            printf(" %4d.%d Hz %3d mg", peaks[n].freq_tenths_hz / 10,
                   peaks[n].freq_tenths_hz % 10, peaks[n].amp_mg);
        }
        printf("\n");
    }
}
