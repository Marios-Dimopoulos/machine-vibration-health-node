#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

#include "adxl345.h"
#include "sampler.h"

/* The ADXL345's INT1 pin, from the "int1-gpios" property of my accel node: PD13. */
static const struct gpio_dt_spec int1 = GPIO_DT_SPEC_GET(DT_NODELABEL(accel), int1_gpios);

/* Given by the INT1 interrupt, taken by the sampler: "a new sample is ready". Starts at 0, max 1. */
static K_SEM_DEFINE(data_ready, 0, 1);
static struct gpio_callback int1_cb;

/* The ping-pong pair, A and B. */
static struct sample_buffer buffers[2] = { { .name = 'A' }, { .name = 'B' } };

/* Room for both buffers in each queue (message size, number of messages, alignment). */
K_MSGQ_DEFINE(full_q, sizeof(struct sample_buffer *), 2, 4);
K_MSGQ_DEFINE(free_q, sizeof(struct sample_buffer *), 2, 4);

/* Runs inside the interrupt, so it only signals; the work happens in the sampler loop. */
static void int1_handler(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	k_sem_give(&data_ready);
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
	if (!adxl345_enable_data_ready()) {
		return false;
	}

	/* Both buffers start out free. */
	for (int i = 0; i < 2; i++) {
		struct sample_buffer *b = &buffers[i];

		k_msgq_put(&free_q, &b, K_NO_WAIT);
	}

	return true;
}

void sampler_thread(void)
{
	struct sample_buffer *buf = NULL;	/* the buffer being filled, NULL if none */
	int sample_count = 0;			/* samples stored in buf so far */
	int dropped_samples_total = 0;		/* since start-up */
	int16_t x, y, z;

	while (1) {
		/*
		 * Sleep until int1_handler gives the semaphore. The 100 ms timeout is a safety net: if
		 * an interrupt is ever missed, INT1 stays high and no new edge comes, but reading the
		 * data below still clears it.
		 */
		bool fresh = (k_sem_take(&data_ready, K_MSEC(100)) == 0);

		/* Must happen after every sample: clears DATA_READY, so INT1 can rise again. */
		if (adxl345_read_xyz(&x, &y, &z) != 0) {
			printk("SPI: data read failed\n");
			continue;
		}

		/* After a timeout the sample came late: not stored, it would break the even spacing. */
		if (!fresh) {
			continue;
		}

		/* Need a buffer to fill. None free: the FFT thread is too slow, throw the sample away. */
		if (buf == NULL) {
			if (k_msgq_get(&free_q, &buf, K_NO_WAIT) != 0) {
				dropped_samples_total++;
				continue;
			}
			sample_count = 0;
		}

		int64_t now = k_uptime_get();

		if (sample_count == 0) {
			buf->start_ms = now;
		}

		buf->x[sample_count] = x;
		buf->y[sample_count] = y;
		buf->z[sample_count] = z;
		sample_count++;

		/* Full: hand it over. full_q has room for both buffers, so this never has to wait. */
		if (sample_count == N_SAMPLES) {
			buf->end_ms = now;
			buf->dropped_samples_total = dropped_samples_total;
			k_msgq_put(&full_q, &buf, K_NO_WAIT);
			buf = NULL;
		}
	}
}
