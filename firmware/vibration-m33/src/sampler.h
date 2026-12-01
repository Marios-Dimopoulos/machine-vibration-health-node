#ifndef SAMPLER_H
#define SAMPLER_H

#include <zephyr/kernel.h>

#include "timing.h"

/* Samples per buffer, at 100 Hz one buffer every ~2.5 s. Larger when the sample rate goes up. */
#define N_SAMPLES	256

/*
 * One buffer of samples, in raw units, one array per axis (the FFT works on one axis at a time).
 * The name, the timing, the sampler's own times and the dropped-sample count travel with the
 * buffer, so no other shared variables are needed.
 */
struct sample_buffer {
	char name;		/* 'A' or 'B' */
	int16_t x[N_SAMPLES];
	int16_t y[N_SAMPLES];
	int16_t z[N_SAMPLES];
	int64_t start_ms;	/* uptime when the first sample was stored */
	int64_t end_ms;		/* uptime when the last sample was stored */
	/* samples thrown away since start-up, because no buffer was free (a running total) */
	int dropped_samples_total;
	/*
	 * How long the sampler spent per stored sample, to judge the CPU load at higher rates:
	 * wake = from the interrupt handler to the sampler running, read = the SPI read,
	 * store = the bookkeeping that puts the sample into the buffer.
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
