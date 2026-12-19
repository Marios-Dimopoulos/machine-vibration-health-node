// SPDX-License-Identifier: MIT
// Talking to the M33 over /dev/rpmsg0: asking for a spectrum and receiving its 27 messages
// (ADR-0014, ADR-0017). The message structs are used only in spectrum_receiver.c; the rest of the
// program sees whole spectra.
#ifndef SPECTRUM_RECEIVER_H
#define SPECTRUM_RECEIVER_H

#include "spectrum.h"

// Asks the M33 for one spectrum: writes "next" to fd. Returns 0, or -1 with the reason in errno.
int request_spectrum(int fd);

// Reads messages until one spectrum is complete, part 0 to part 26 in order, each with the right
// length and the same spectrum number (ADR-0014). Anything else is reported and dropped, and it
// waits for the next part 0, which always starts a new spectrum. Returns 0 with a complete
// spectrum, or -1 if read() failed, with the reason in errno. Waits as long as no message comes.
int receive_spectrum(int fd, struct spectrum *spectrum);

#endif
