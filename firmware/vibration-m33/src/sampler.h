#ifndef SAMPLER_H
#define SAMPLER_H

#include <zephyr/kernel.h>

/* Samples per buffer, at 100 Hz one buffer every ~2.5 s. Larger when the sample rate goes up. */
#define N_SAMPLES	256

/*
 * One buffer of samples, in counts, one array per axis (the FFT works on one axis at a time).
 * The name, the timing and the overrun count travel with the buffer, so no other shared variables
 * are needed.
 */
struct sample_buffer {
	char name;		/* 'A' or 'B' */
	int16_t x[N_SAMPLES];
	int16_t y[N_SAMPLES];
	int16_t z[N_SAMPLES];
	int64_t start_ms;	/* uptime when the first sample was stored */
	int64_t end_ms;		/* uptime when the last sample was stored */
	int overruns;		/* samples thrown away so far, because no buffer was free */
};

/*
 * Two queues of buffer pointers, defined in sampler.c. A buffer is always either in one queue or
 * held by exactly one thread.
 * full_q: sampler -> processing, "this one is full".
 * free_q: processing -> sampler, "done with it, you can fill it again".
 */
extern struct k_msgq full_q;
extern struct k_msgq free_q;

/* Listen on INT1, then let the sensor drive it, and make both buffers free. false if that fails. */
bool sampler_init(void);

/* The sampling loop. It runs in the main thread, which main() turns into the sampler. Never returns. */
void sampler_thread(void);

#endif
