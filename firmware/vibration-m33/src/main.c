#include <zephyr/kernel.h>

#include "adxl345.h"
#include "sampler.h"
#include "status_led.h"

/*
 * Start-up only: check each part in order, then become the sampler. The FFT thread
 * (fft.c) starts by itself at boot and waits for full buffers. The data cache is already on
 * (cache.c, before the drivers start).
 */
int main(void)
{
	/* Goes to the console: UART4, header CN1 (set by the board files). */
	printk("hello from the M33\n");

	/* LD3 first: it is the error signal for everything after it. */
	if (!status_led_init()) {
		return 0;
	}

	/* The sensor (ID, rate, range), then the interrupt. Something is wrong: LD3 steady on. */
	if (!adxl345_init() || !sampler_init()) {
		status_led_on();
		return 0;
	}

	sampler_thread();
	return 0;
}
