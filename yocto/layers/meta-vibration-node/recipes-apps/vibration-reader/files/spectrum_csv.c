// SPDX-License-Identifier: MIT
// Saving a spectrum as CSV (see spectrum_csv.h).
#include <errno.h>
#include <stdio.h>

#include "spectrum_csv.h"

int save_spectrum_csv(const struct spectrum *spectrum, const char *path)
{
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        return -1;
    }

    // Which spectrum this is: a comment line, which Python's tools can skip, for the graph's title.
    fprintf(file, "# spectrum %u, %.1f Hz, %d samples per axis, dropped %u, bad %u\n",
            spectrum->spectrum_number, spectrum->sample_rate_hz, SAMPLES_PER_AXIS,
            spectrum->dropped_samples_total, spectrum->bad_buffers_total);
    fprintf(file, "bin,frequency_hz,x_mg,y_mg,z_mg\n");

    // Bin k is the frequency k x rate / N, computed here on Linux (ADR-0014). 4 decimals keep the
    // noise floor (hundredths of a mg) visible.
    for (int bin = 0; bin < SPECTRUM_BINS; bin++) {
        float frequency_hz = bin * spectrum->sample_rate_hz / SAMPLES_PER_AXIS;
        fprintf(file, "%d,%.3f,%.4f,%.4f,%.4f\n", bin, frequency_hz,
                spectrum->amplitude_mg[0][bin], spectrum->amplitude_mg[1][bin],
                spectrum->amplitude_mg[2][bin]);
    }

    // A write already failed: fprintf set errno then. Kept across fclose(), which may change it.
    if (ferror(file)) {
        int write_errno = errno;
        fclose(file);
        errno = write_errno;
        return -1;
    }

    // fprintf only fills a buffer in memory: a write error (a full or failing SD card) may show
    // only now, when fclose() writes the rest out.
    if (fclose(file) != 0) {
        return -1;
    }
    return 0;
}
