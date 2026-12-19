#ifndef SAMPLER_H
#define SAMPLER_H

#include <zephyr/kernel.h>

#include "spectrum_message.h"
#include "timing.h"

/* SAMPLES_PER_AXIS, the samples in one buffer, comes from spectrum_message.h, shared with Linux. */

/*
 * One buffer of samples, in raw units, one array per axis (the FFT works on one axis at a time).
 * The name, the rate measurement, the sampler's own times and the loss information travel with the
 * buffer, so no other shared variables are needed.
 */
struct sample_buffer {
	char name;		/* 'A' or 'B' */
	int16_t x[SAMPLES_PER_AXIS];
	int16_t y[SAMPLES_PER_AXIS];
	int16_t z[SAMPLES_PER_AXIS];
	/*
	 * The sample rate over this buffer: rate_samples samples arrived in rate_cycles CPU cycles,
	 * measured between two watermark interrupts (sampler.c). fs = rate_samples / time.
	 */
	uint32_t rate_samples;
	uint32_t rate_cycles;
	/*
	 * true if the buffer cannot be trusted: samples lost (Overrun), a missed interrupt or a failed
	 * SPI read while it filled. Its spectrum or its rate would be wrong (sampler.c).
	 */
	bool bad;
	/* samples thrown away since start-up, because no buffer was free (a running total) */
	uint32_t dropped_samples_total;
	/*
	 * How long the sampler spent while filling this buffer, to judge the CPU load at higher rates:
	 * wake = from the interrupt handler to the sampler running (once per batch), read = the SPI
	 * read of one sample, store = the bookkeeping that puts one sample into the buffer.
	 */
	struct timing_result wake;
	struct timing_result read;
	struct timing_result store;
};

/*
 * Two queues of buffer pointers, defined in sampler.c. A buffer is always either in one queue or
 * held by exactly one thread.
 * full_q: sampler -> FFT thread, "this one is full".
 * free_q: FFT thread -> sampler, "done with it, you can fill it again".
 */
extern struct k_msgq full_q;
extern struct k_msgq free_q;

/* Listen on INT1, then let the sensor drive it, and make both buffers free. false if that fails. */
bool sampler_init(void);

/* The sampling loop. It runs in the main thread, which main() turns into the sampler. Never
 * returns.
 */
void sampler_thread(void);

#endif
