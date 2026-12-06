#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

#include "adxl345.h"
#include "sampler.h"
#include "timing.h"

/* The ADXL345's INT1 pin, from the "int1-gpios" property of my accel node: PD13. */
static const struct gpio_dt_spec int1 = GPIO_DT_SPEC_GET(DT_NODELABEL(accel), int1_gpios);

/*
 * Given by the INT1 interrupt, taken by the sampler: "16 samples wait in the FIFO". Starts at 0,
 * max 1.
 */
static K_SEM_DEFINE(fifo_ready, 0, 1);
static struct gpio_callback int1_cb;

/* The ping-pong pair, A and B. */
static struct sample_buffer buffers[2] = { { .name = 'A' }, { .name = 'B' } };

/* Room for both buffers in each queue (message size, number of messages, alignment). */
K_MSGQ_DEFINE(full_q, sizeof(struct sample_buffer *), 2, 4);
K_MSGQ_DEFINE(free_q, sizeof(struct sample_buffer *), 2, 4);

/*
 * Longest sleep without an interrupt. A watermark comes every 16 samples (160 ms at 100 Hz), so a
 * timeout means a missed interrupt: INT1 then stays high and no new edge comes, until the FIFO is
 * emptied below the watermark. The timeout empties it anyway.
 */
#define WAKE_TIMEOUT_MS	500

/*
 * Cycle counter when the interrupt handler ran: the moment the FIFO reached 16 samples. Used for the
 * "wake" time and the rate. volatile: written in the interrupt behind the sampler's back, so the
 * compiler must really read it from memory each time. A 32-bit write is one instruction on the
 * M33, so it is never seen half-written.
 */
static volatile uint32_t irq_cycles;

/* Runs inside the interrupt, so it only signals; the work happens in the sampler loop. */
static void int1_handler(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	irq_cycles = k_cycle_get_32();
	k_sem_give(&fifo_ready);
}

bool sampler_init(void)
{
	/* The M33 side first: PD13 as an input, with an interrupt on its rising edge. */
	if (!gpio_is_ready_dt(&int1)) {
		printk("INT1: GPIO port not ready\n");
		return false;
	}

	if (gpio_pin_configure_dt(&int1, GPIO_INPUT) != 0) {
		printk("INT1: configure failed\n");
		return false;
	}

	/* "For pin 13, call int1_handler", handed to GPIOD's driver. */
	gpio_init_callback(&int1_cb, int1_handler, BIT(int1.pin));
	if (gpio_add_callback_dt(&int1, &int1_cb) != 0 ||
	    gpio_pin_interrupt_configure_dt(&int1, GPIO_INT_EDGE_TO_ACTIVE) != 0) {
		printk("INT1: interrupt setup failed\n");
		return false;
	}

	/* Then the sensor side, so its first rising edge always finds someone listening. */
	if (!adxl345_enable_watermark()) {
		return false;
	}

	/* Both buffers start out free. */
	for (int i = 0; i < 2; i++) {
		struct sample_buffer *b = &buffers[i];

		k_msgq_put(&free_q, &b, K_NO_WAIT);
	}

	return true;
}

/*
 * The rate over a buffer. Each batch starts with a watermark interrupt, the moment the FIFO reached
 * 16 samples, and the FIFO is emptied in each batch, so between two interrupts exactly as many
 * samples arrived as were read in between. Each batch notes its start: the interrupt's time and how
 * many samples were read before it. The buffer's first batch start subtracted from a later one gives
 * samples per cycles. Exact to the interrupt's timing, not to the batch: a sample waits up to 16
 * periods in the FIFO before it is stored.
 */
void sampler_thread(void)
{
	struct sample_buffer *buf = NULL;	/* the buffer being filled, NULL if none */
	uint32_t buf_sample_count = 0;		/* samples stored in buf so far */
	uint32_t dropped_samples_total = 0;	/* since start-up */
	uint32_t samples_read_total = 0;	/* every sample taken out of the FIFO since start-up */
	/*
	 * Noted at the interrupt of the batch where buf got its first sample (which can be in the
	 * middle of that batch): the interrupt's time, and the samples read before it.
	 */
	uint32_t buf_start_cycles = 0;
	uint32_t samples_read_before_buf = 0;
	int16_t x, y, z;
	/* The sampler's own times while filling the current buffer (timing.c). */
	struct timing_stats wake_stats, read_stats, store_stats;

	timing_reset(&wake_stats);
	timing_reset(&read_stats);
	timing_reset(&store_stats);

	while (1) {
		/* Sleep until the watermark interrupt (16 samples waiting), or the safety timeout. */
		bool woke_by_irq = (k_sem_take(&fifo_ready, K_MSEC(WAKE_TIMEOUT_MS)) == 0);
		uint32_t awake_cycles = k_cycle_get_32();

		/* This batch's start, for the rate: the interrupt's time, and the samples read before it. */
		uint32_t batch_start_cycles = irq_cycles;
		uint32_t samples_read_before_batch = samples_read_total;

		/* The Overrun bit first: emptying the FIFO clears it (ADXL345 Rev. G, p. 20). */
		bool overrun = false;
		uint8_t fifo_entries = 0;

		if (adxl345_overrun(&overrun) != 0 || adxl345_fifo_entries(&fifo_entries) != 0) {
			printk("SPI: FIFO status read failed\n");
			continue;
		}

		/*
		 * Lost samples, or a wake without an interrupt (no valid batch start for the rate): the
		 * buffer being filled cannot be trusted. With no buffer being filled, the buffer that starts
		 * in this batch is bad too (below): its samples come after the gap, but its rate is measured
		 * from this batch's interrupt, so the lost samples fall inside its time and not its count.
		 */
		if ((overrun || !woke_by_irq) && buf != NULL) {
			buf->bad = true;
		}

		if (woke_by_irq) {
			timing_add(&wake_stats, awake_cycles - irq_cycles);
		}

		/* Empty the FIFO: every waiting sample, oldest first, one 7-byte read each. */
		for (int i = 0; i < fifo_entries; i++) {
			uint32_t read_start_cycles = k_cycle_get_32();

			if (adxl345_read_xyz(&x, &y, &z) != 0) {
				printk("SPI: data read failed\n");
				if (buf != NULL) {
					buf->bad = true;
				}
				break;
			}
			uint32_t read_end_cycles = k_cycle_get_32();

			samples_read_total++;

			/* Need a buffer to fill. None free: the FFT thread is too slow, drop the sample. */
			if (buf == NULL) {
				if (k_msgq_get(&free_q, &buf, K_NO_WAIT) != 0) {
					dropped_samples_total++;
					continue;
				}
				buf_sample_count = 0;
				buf->bad = overrun || !woke_by_irq;
				buf_start_cycles = batch_start_cycles;
				samples_read_before_buf = samples_read_before_batch;
				timing_reset(&wake_stats);
				timing_reset(&read_stats);
				timing_reset(&store_stats);
			}

			buf->x[buf_sample_count] = x;
			buf->y[buf_sample_count] = y;
			buf->z[buf_sample_count] = z;
			buf_sample_count++;

			/* Unsigned subtraction is right across a counter wrap. */
			uint32_t stored_cycles = k_cycle_get_32();

			timing_add(&read_stats, read_end_cycles - read_start_cycles);
			timing_add(&store_stats, stored_cycles - read_end_cycles);

			/* Full: hand it over. full_q has room for both buffers, so this never has to wait. */
			if (buf_sample_count == N_SAMPLES) {
				buf->rate_samples = samples_read_before_batch - samples_read_before_buf;
				buf->rate_cycles = batch_start_cycles - buf_start_cycles;
				buf->dropped_samples_total = dropped_samples_total;
				buf->wake = timing_summary(&wake_stats);
				buf->read = timing_summary(&read_stats);
				buf->store = timing_summary(&store_stats);
				k_msgq_put(&full_q, &buf, K_NO_WAIT);
				buf = NULL;
			}
		}
	}
}
