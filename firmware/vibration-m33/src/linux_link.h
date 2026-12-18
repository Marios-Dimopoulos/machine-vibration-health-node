#ifndef LINUX_LINK_H
#define LINUX_LINK_H

#include <stddef.h>
#include <zephyr/sys/atomic.h>

/*
 * 1 when Linux has asked for one spectrum and has not got it yet. Set by the link thread when
 * Linux writes "next", taken (set back to 0) by the FFT thread when it sends that spectrum
 * (ADR-0017). Atomic: two threads use it, and taking it must read and clear it in one step.
 * Defined in linux_link.c.
 */
extern atomic_t requested_spectrum;

/*
 * Send one message to Linux on my endpoint: at most 496 bytes (SPECTRUM_MESSAGE_MAX_BYTES); a
 * longer one is refused, since OpenAMP would silently cut it. Waits while all the slots towards
 * Linux are full, up to 15 s. Returns 0, or a negative OpenAMP error code. Never call it from the
 * sampler: it can wait.
 */
int linux_link_send(const void *data, size_t length);

#endif
