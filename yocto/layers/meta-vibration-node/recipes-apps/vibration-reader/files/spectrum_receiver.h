// SPDX-License-Identifier: MIT
// Talking to the M33 over /dev/rpmsg0: asking for a spectrum and receiving its 27 messages
// (ADR-0014, ADR-0017). The message structs are used only in spectrum_receiver.c; the rest of the
// program sees whole spectra.
#ifndef SPECTRUM_RECEIVER_H
#define SPECTRUM_RECEIVER_H

#include "spectrum.h"

// The longest wait for the next message before receive_spectrum() gives up. Normal waits are
// shorter: up to about 641 ms (one 632 ms buffer, the FFT and the send), about 1.27 s when the next
// buffer is bad (the M33 keeps the request for the buffer after it). 2 s is about three buffers.
#define SPECTRUM_TIMEOUT_MS 2000

// Asks the M33 for one spectrum: writes "next" to fd. Returns 0, or -1 with the reason in errno.
int request_spectrum(int fd);

// Reads messages until one spectrum is complete, part 0 to part 26 in order, each with the right
// length and the same spectrum number (ADR-0014). Anything else is reported and dropped, and it
// waits for the next part 0, which always starts a new spectrum. Returns 0 with a complete
// spectrum, or -1 with the reason in errno: ETIMEDOUT if no message came for SPECTRUM_TIMEOUT_MS
// (a half-built spectrum is then dropped), otherwise the error of poll() or read().
int receive_spectrum(int fd, struct spectrum *spectrum);

#endif
