#ifndef SAMPLER_H
#define SAMPLER_H

#include <zephyr/kernel.h>

#include "timing.h"

/*
 * Samples per buffer, and the FFT's size: a power of 2 from 32 to 4096 (CMSIS-DSP, checked in
 * fft.c). At 3200 Hz: one buffer every 0.64 s, bins of 3200 / 2048 = 1.56 Hz. The sensor runs a
 * little fast (about 3243 Hz measured), so in practice 0.63 s and 1.58 Hz.
 */
#define N_SAMPLES	2048

/*
 * One buffer of samples, in raw units, one array per axis (the FFT works on one axis at a time).
 * The name, the rate measurement, the sampler's own times and the loss information travel with the
 * buffer, so no other shared variables are needed.
 */
struct sample_buffer {
	char name;		/* 'A' or 'B' */
	int16_t x[N_SAMPLES];
	int16_t y[N_SAMPLES];
	int16_t z[N_SAMPLES];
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
