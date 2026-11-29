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

/* The ADXL345's INT1 pin, from the "int1-gpios" property of my accel node: PD13. */
static const struct gpio_dt_spec int1 = GPIO_DT_SPEC_GET(DT_NODELABEL(accel), int1_gpios);

/* ADXL345 registers and values (ADXL345 Rev. G: SPI p. 14, rates Table 7 p. 13, registers p. 24-26). */
#define ADXL345_REG_DEVID	0x00
#define ADXL345_REG_BW_RATE	0x2C
#define ADXL345_REG_POWER_CTL	0x2D
#define ADXL345_REG_INT_ENABLE	0x2E
#define ADXL345_REG_INT_MAP	0x2F
#define ADXL345_REG_DATAX0	0x32	/* first of the 6 data registers, 0x32 to 0x37 */
#define ADXL345_DEVID		0xE5	/* fixed device ID */
#define ADXL345_RATE_100HZ	0x0A	/* BW_RATE rate code 1010: 100 Hz output data rate */
#define ADXL345_MEASURE		0x08	/* POWER_CTL bit 3: 1 = measure, 0 = standby */
#define ADXL345_DATA_READY	0x80	/* bit 7 in INT_ENABLE and INT_MAP */
#define ADXL345_READ		0x80	/* bit 7 of the first byte: 1 = read, 0 = write */
#define ADXL345_MULTI		0x40	/* bit 6 of the first byte: 1 = several registers in a row */
/* Default DATA_FORMAT (0x00, p. 24): +-2 g, 10-bit, 256 counts per g typical (p. 3). */
#define ADXL345_COUNTS_PER_G	256

/* How often main prints X, Y, Z, in ms. */
#define REPORT_MS		200

/* Given by the INT1 interrupt, taken by main: "a new sample is ready". Starts at 0, max 1. */
static K_SEM_DEFINE(data_ready, 0, 1);
static struct gpio_callback int1_cb;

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

/* Write one register: byte 1 = address (bit 7 = 0: write), byte 2 = the value. Nothing comes back. */
static int adxl345_write_reg(uint8_t reg, uint8_t value)
{
	uint8_t tx[2] = { reg, value };

	const struct spi_buf tx_buf = { .buf = tx, .len = sizeof(tx) };
	const struct spi_buf_set tx_set = { .buffers = &tx_buf, .count = 1 };

	/* CS low, 2 bytes out, CS high. */
	return spi_write_dt(&accel, &tx_set);
}

/*
 * Read the 6 data registers (X, Y, Z, 2 bytes each) in one transfer: byte 1 = read + multi +
 * 0x32, then 6 more bytes for the answers. Reading them clears DATA_READY, so INT1 goes low again
 * (p. 19).
 */
static int adxl345_read_data(uint8_t data[6])
{
	uint8_t tx[7] = { ADXL345_READ | ADXL345_MULTI | ADXL345_REG_DATAX0 };
	uint8_t rx[7];

	const struct spi_buf tx_buf = { .buf = tx, .len = sizeof(tx) };
	const struct spi_buf rx_buf = { .buf = rx, .len = sizeof(rx) };
	const struct spi_buf_set tx_set = { .buffers = &tx_buf, .count = 1 };
	const struct spi_buf_set rx_set = { .buffers = &rx_buf, .count = 1 };

	int err = spi_transceive_dt(&accel, &tx_set, &rx_set);

	for (int i = 0; i < 6; i++) {
		data[i] = rx[i + 1];
	}
	return err;
}

/*
 * One axis, from its two bytes to milli-g. The value is two's complement, low byte first (p. 27):
 * the int16_t cast makes the top bit count as negative, so 0xFF63 is -157, not 65379.
 */
static int adxl345_to_mg(uint8_t low, uint8_t high)
{
	int16_t counts = (int16_t)((high << 8) | low);

	return counts * 1000 / ADXL345_COUNTS_PER_G;
}

/*
 * Start measuring at 100 Hz. The sensor powers up in standby (p. 26). Standby first, so the
 * settings change while it is stopped, even if it still runs from an earlier start of the M33.
 * Then read both registers back, to prove that the writes arrived.
 */
static bool adxl345_start(void)
{
	uint8_t rate = 0;
	uint8_t power = 0;

	if (adxl345_write_reg(ADXL345_REG_POWER_CTL, 0x00) != 0 ||
	    adxl345_write_reg(ADXL345_REG_BW_RATE, ADXL345_RATE_100HZ) != 0 ||
	    adxl345_write_reg(ADXL345_REG_POWER_CTL, ADXL345_MEASURE) != 0) {
		printk("SPI: write failed\n");
		return false;
	}

	if (adxl345_read_reg(ADXL345_REG_BW_RATE, &rate) != 0 ||
	    adxl345_read_reg(ADXL345_REG_POWER_CTL, &power) != 0) {
		printk("SPI: read-back failed\n");
		return false;
	}

	printk("BW_RATE = 0x%02X, POWER_CTL = 0x%02X\n", rate, power);
	return (rate == ADXL345_RATE_100HZ) && (power == ADXL345_MEASURE);
}

/* Runs inside the interrupt, so it only signals; the work happens in main. */
static void int1_handler(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	k_sem_give(&data_ready);
}

/*
 * PD13 as an input, with an interrupt on its rising edge (low to high = new sample ready).
 * Then route DATA_READY to INT1 and enable it, in that order (p. 26: configure interrupts before
 * enabling their outputs).
 */
static bool int1_start(void)
{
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

	/* INT_MAP bit 7 = 0: DATA_READY to INT1. Then INT_ENABLE bit 7 = 1: drive the pin. */
	if (adxl345_write_reg(ADXL345_REG_INT_MAP, 0x00) != 0 ||
	    adxl345_write_reg(ADXL345_REG_INT_ENABLE, ADXL345_DATA_READY) != 0) {
		printk("INT1: sensor setup failed\n");
		return false;
	}

	return true;
}

int main(void)
{
	uint8_t devid = 0;
	uint8_t data[6];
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

	/* Only if the ID is right: start measuring, then the interrupt. */
	if (ok) {
		ok = adxl345_start();
	}
	if (ok) {
		ok = int1_start();
	}

	/* Something is wrong: LD3 steady on. */
	if (!ok) {
		gpio_pin_set_dt(&led, 1);
		return 0;
	}

	/* All good: read every sample, print X, Y, Z and toggle LD3 every REPORT_MS. */
	int64_t next_report = k_uptime_get() + REPORT_MS;

	while (1) {
		/*
		 * Sleep until int1_handler gives the semaphore. The 100 ms timeout is a safety net: if
		 * an interrupt is ever missed, INT1 stays high and no new edge comes, but reading the
		 * data below still clears it. Either way the data is read, so the result is not needed.
		 */
		(void)k_sem_take(&data_ready, K_MSEC(100));

		/* Must happen after every sample: clears DATA_READY, so INT1 can rise again. */
		if (adxl345_read_data(data) != 0) {
			printk("SPI: data read failed\n");
		}

		if (k_uptime_get() >= next_report) {
			/* data = X0 X1 Y0 Y1 Z0 Z1 */
			printk("X = %5d mg   Y = %5d mg   Z = %5d mg\n",
			       adxl345_to_mg(data[0], data[1]),
			       adxl345_to_mg(data[2], data[3]),
			       adxl345_to_mg(data[4], data[5]));
			gpio_pin_toggle_dt(&led);
			next_report += REPORT_MS;
		}
	}

	return 0;
}
