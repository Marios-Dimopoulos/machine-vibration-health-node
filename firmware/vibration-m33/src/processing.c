#include <zephyr/kernel.h>

#include "adxl345.h"
#include "sampler.h"
#include "status_led.h"

/* Zephyr: a smaller number is a higher priority. main (the sampler) runs at 0. */
#define PROCESSING_PRIORITY	5
#define PROCESSING_STACK_SIZE	2048

/* The mean of one axis of a buffer, in milli-g. Multiply before dividing, so nothing rounds to 0. */
static int mean_mg(const int16_t *axis)
{
	int32_t sum = 0;

	for (int i = 0; i < N_SAMPLES; i++) {
		sum += axis[i];
	}
	return sum * 1000 / (N_SAMPLES * ADXL345_COUNTS_PER_G);
}

/*
 * The processing thread: sleeps until a buffer is full, works on it, gives it back. For now the
 * "work" is a summary; the FFT comes here in the next step. It must give each buffer back before
 * the sampler fills the other one, or samples are lost (counted as overruns).
 */
static void processing_thread(void *p1, void *p2, void *p3)
{
	struct sample_buffer *buf;

	while (1) {
		k_msgq_get(&full_q, &buf, K_FOREVER);

		/* N_SAMPLES samples span N_SAMPLES - 1 intervals. Rate in tenths of a Hz, no floats. */
		int ms = (int)(buf->end_ms - buf->start_ms);
		int rate_x10 = (ms > 0) ? (N_SAMPLES - 1) * 10000 / ms : 0;

		printk("buffer %c: %d ms, %d.%d Hz, mean X = %d mg  Y = %d mg  Z = %d mg, overruns %d\n",
		       buf->name, ms, rate_x10 / 10, rate_x10 % 10,
		       mean_mg(buf->x), mean_mg(buf->y), mean_mg(buf->z), buf->overruns);
		status_led_toggle();

		/* Done: the sampler may fill it again. */
		k_msgq_put(&free_q, &buf, K_NO_WAIT);
	}
}

/* Created and started at boot. It waits in k_msgq_get until the sampler hands over a buffer. */
K_THREAD_DEFINE(processing_id, PROCESSING_STACK_SIZE, processing_thread, NULL, NULL, NULL,
		PROCESSING_PRIORITY, 0, 0);
