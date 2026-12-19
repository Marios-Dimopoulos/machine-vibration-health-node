// SPDX-License-Identifier: MIT
// A debugging check, to be removed once the transfer is trusted: the three strongest peaks of each
// axis, found and printed exactly as the M33 does (find_peaks() and print_peaks() in its fft.c).
// For the same spectrum number, the lines must be identical to the M33 console's: a float in the
// wrong place would change them.
#ifndef PEAKS_H
#define PEAKS_H

#include "spectrum.h"

// Prints one line per axis (X, Y, Z): its three strongest peaks, strongest first.
void print_peaks(const struct spectrum *spectrum);

#endif
