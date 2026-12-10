#include <zephyr/kernel.h>

#include "adxl345.h"
#include "sampler.h"
#include "status_led.h"

/*
 * Start-up only: check each part in order, then become the sampler. The FFT thread (fft.c) and
 * the link to Linux (linux_link.c) start by themselves at boot: the FFT thread waits for full
 * buffers, the link waits for Linux.
 */
int main(void)
{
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
