#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>

/*
 * LD3, from the board's device tree: alias led0 -> led_3 -> gpios = <&gpioh 12 GPIO_ACTIVE_HIGH>.
 * Filled in at build time: port = GPIOH's device, pin = 12, flags = active high.
 */
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

/*
 * The ADXL345, from my overlay: node "accel" under spi1. Filled in at build time:
 * bus = SPI1's device, chip select = PD2, 1 MHz. The settings below are not in the device tree:
 * the M33 drives the clock, 8-bit words, MSB first, SPI mode 3 (CPOL = 1, CPHA = 1,
 * ADXL345 Rev. G, p. 14).
 */
static const struct spi_dt_spec accel = SPI_DT_SPEC_GET(DT_NODELABEL(accel),
		SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB |
		SPI_MODE_CPOL | SPI_MODE_CPHA);

/* ADXL345 registers and values (ADXL345 Rev. G, p. 14 and p. 24). */
#define ADXL345_REG_DEVID	0x00
#define ADXL345_DEVID		0xE5	/* fixed device ID */
#define ADXL345_READ		0x80	/* bit 7 of the first byte: 1 = read, 0 = write */

/* Read one register: byte 1 = read bit + address, byte 2 = anything; the answer comes in byte 2. */
static int adxl345_read_reg(uint8_t reg, uint8_t *value)
{
	uint8_t tx[2] = { ADXL345_READ | reg, 0x00 };
	uint8_t rx[2];

	/* The SPI API takes a list of buffers; here each list holds one buffer of 2 bytes. */
	const struct spi_buf tx_buf = { .buf = tx, .len = sizeof(tx) };
	const struct spi_buf rx_buf = { .buf = rx, .len = sizeof(rx) };
	const struct spi_buf_set tx_set = { .buffers = &tx_buf, .count = 1 };
	const struct spi_buf_set rx_set = { .buffers = &rx_buf, .count = 1 };

	/* CS low, 2 bytes out and 2 bytes in at the same time, CS high. */
	int err = spi_transceive_dt(&accel, &tx_set, &rx_set);

	*value = rx[1];
	return err;
}

int main(void)
{
	uint8_t devid = 0;
	bool ok = true;

	/* Goes to the console: UART4, header CN1 (set by the board files). */
	printk("hello from the M33\n");

	/* The GPIOH driver's init ran at boot; check that it succeeded. */
	if (!gpio_is_ready_dt(&led)) {
		printk("LED: GPIO port not ready\n");
		return 0;
	}

	/* PH12 as an output, starting off. */
	if (gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE) != 0) {
		printk("LED: configure failed\n");
		return 0;
	}

	/* The SPI1 driver's init ran at boot; check that it succeeded. */
	if (!spi_is_ready_dt(&accel)) {
		printk("SPI: not ready\n");
		ok = false;
	} else if (adxl345_read_reg(ADXL345_REG_DEVID, &devid) != 0) {
		printk("SPI: transfer failed\n");
		ok = false;
	} else {
		printk("DEVID = 0x%02X (expected 0x%02X)\n", devid, ADXL345_DEVID);
		ok = (devid == ADXL345_DEVID);
	}

	/* Something is wrong: LD3 steady on. */
	if (!ok) {
		gpio_pin_set_dt(&led, 1);
		return 0;
	}

	/* All good: LD3 blinks. */
	while (1) {
		gpio_pin_toggle_dt(&led);
		/* The thread sleeps; the CPU is free for others in the meantime. */
		k_msleep(500);
	}

	return 0;
}
