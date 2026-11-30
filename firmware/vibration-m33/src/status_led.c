#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

#include "status_led.h"

/*
 * LD3, from the board's device tree: alias led0 -> led_3 -> gpios = <&gpioh 12 GPIO_ACTIVE_HIGH>.
 * Filled in at build time: port = GPIOH's device, pin = 12, flags = active high.
 */
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

bool status_led_init(void)
{
	/* The GPIOH driver's init ran at boot; check that it succeeded. */
	if (!gpio_is_ready_dt(&led)) {
		printk("LED: GPIO port not ready\n");
		return false;
	}

	/* PH12 as an output, starting off. */
	if (gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE) != 0) {
		printk("LED: configure failed\n");
		return false;
	}

	return true;
}

void status_led_on(void)
{
	gpio_pin_set_dt(&led, 1);
}

void status_led_toggle(void)
{
	gpio_pin_toggle_dt(&led);
}
