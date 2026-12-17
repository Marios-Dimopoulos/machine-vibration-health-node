#ifndef LINUX_LINK_H
#define LINUX_LINK_H

#include <zephyr/sys/atomic.h>

/*
 * 1 when Linux has asked for one spectrum and has not got it yet. Set by the link thread when
 * Linux writes "next", taken (set back to 0) by the FFT thread when it sends that spectrum
 * (ADR-0017). Atomic: two threads use it, and taking it must read and clear it in one step.
 * Defined in linux_link.c.
 */
extern atomic_t requested_spectrum;

#endif
