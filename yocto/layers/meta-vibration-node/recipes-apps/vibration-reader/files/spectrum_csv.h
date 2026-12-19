// SPDX-License-Identifier: MIT
// Saving one spectrum as a CSV text file, to look at it on my PC (tools/ plots it). Not used by
// the detection: only for my eyes.
#ifndef SPECTRUM_CSV_H
#define SPECTRUM_CSV_H

#include "spectrum.h"

// Writes the spectrum to path: a comment line with part 0's information, the column names, then
// one line per bin (bin, frequency, X, Y, Z). Replaces the file if it exists. Returns 0, or -1
// with the reason in errno.
int save_spectrum_csv(const struct spectrum *spectrum, const char *path);

#endif
