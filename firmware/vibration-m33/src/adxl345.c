#include <zephyr/kernel.h>
#include <zephyr/drivers/spi.h>

#include "adxl345.h"

/* Page numbers in this file: ADXL345 datasheet Rev. G. */

/*
 * The ADXL345, from my overlay: node "accel" under spi1. Filled in at build time:
 * bus = SPI1's device, chip select = PD2, at most 5 MHz (3.07 MHz in practice, see the overlay).
 * The settings below are not in the device tree:
 * the M33 drives the clock, 8-bit words, MSB first, SPI mode 3 (CPOL = 1, CPHA = 1).
 */
static const struct spi_dt_spec accel = SPI_DT_SPEC_GET(DT_NODELABEL(accel),
		SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB |
		SPI_MODE_CPOL | SPI_MODE_CPHA);

/* ADXL345 registers and values. */
#define ADXL345_REG_DEVID	0x00
#define ADXL345_REG_BW_RATE	0x2C
#define ADXL345_REG_POWER_CTL	0x2D
#define ADXL345_REG_INT_ENABLE	0x2E
#define ADXL345_REG_INT_MAP	0x2F
#define ADXL345_REG_INT_SOURCE	0x30	/* which interrupt events happened (read only) */
#define ADXL345_REG_DATA_FORMAT	0x31
#define ADXL345_REG_DATAX0	0x32	/* first of the 6 data registers, 0x32 to 0x37 */
#define ADXL345_REG_FIFO_CTL	0x38	/* FIFO mode and watermark */
#define ADXL345_REG_FIFO_STATUS	0x39	/* bits 5:0 = samples waiting in the FIFO */
#define ADXL345_DEVID		0xE5	/* fixed device ID */
/* BW_RATE: rate code 1111, 3200 Hz output data rate, 1600 Hz bandwidth. */
#define ADXL345_BW_RATE		0x0F
#define ADXL345_MEASURE		0x08	/* POWER_CTL bit 3: 1 = measure, 0 = standby */
/*
 * DATA_FORMAT: self-test off, 4-wire SPI (bit 6 = 0; 1 would make SDO unused), interrupts
 * active high (bit 5 = 0; matches GPIO_ACTIVE_HIGH in my overlay), 10-bit (FULL_RES, bit 3 = 0),
 * right-justified with sign extension (bit 2 = 0), +-4 g (bits 1:0 = 01). +-4 g and not +-2 g:
 * at 3200 Hz the +-2 g mode's lowest bit is always 0 (p. 32), so both give the same 7.8 mg steps,
 * and in +-4 g every bit is real (ADR-0011). Written even where it matches the reset value, so it
 * never depends on what an earlier run left in the sensor.
 */
#define ADXL345_DATA_FORMAT	0x01
/*
 * FIFO_CTL: bits 7:6 = 10, stream mode (the FIFO keeps the newest 32 samples); bits 4:0 = 16, the
 * watermark: the watermark interrupt is up while 16 or more samples wait.
 */
#define ADXL345_FIFO_STREAM_16	0x90
#define ADXL345_WATERMARK	0x02	/* bit 1 in INT_ENABLE, INT_MAP and INT_SOURCE */
#define ADXL345_OVERRUN		0x01	/* bit 0 in INT_SOURCE: data was lost */
#define ADXL345_READ		0x80	/* bit 7 of the first byte: 1 = read, 0 = write */
#define ADXL345_MULTI		0x40	/* bit 6 of the first byte: 1 = several registers in a row */

/* Read one register: byte 1 = read bit + address, byte 2 = anything; the answer comes in byte 2. */
static int read_reg(uint8_t reg, uint8_t *value)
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
static int write_reg(uint8_t reg, uint8_t value)
{
	uint8_t tx[2] = { reg, value };

	const struct spi_buf tx_buf = { .buf = tx, .len = sizeof(tx) };
	const struct spi_buf_set tx_set = { .buffers = &tx_buf, .count = 1 };

	/* CS low, 2 bytes out, CS high. */
	return spi_write_dt(&accel, &tx_set);
}

/*
 * One axis, from its two bytes to raw units. The value is two's complement, low byte first:
 * the int16_t cast makes the top bit count as negative, so 0xFF63 is -157, not 65379.
 */
static int16_t to_raw_units(uint8_t low, uint8_t high)
{
	return (int16_t)((high << 8) | low);
}

/*
 * Start measuring with the rate and range above, through the FIFO. The sensor powers up in standby.
 * Standby first, so the settings change while it is stopped, even if it still runs from an earlier
 * start of the M33. Then read the registers back, to prove that the writes arrived.
 */
static bool start_measuring(void)
{
	uint8_t format = 0;
	uint8_t fifo = 0;
	uint8_t rate = 0;
	uint8_t power = 0;
	uint8_t old_entries = 0;
	int16_t x, y, z;

	if (write_reg(ADXL345_REG_POWER_CTL, 0x00) != 0 ||
	    adxl345_fifo_entries(&old_entries) != 0) {
		printk("SPI: standby failed\n");
		return false;
	}

	/*
	 * Throw away what an earlier run left in the FIFO. Stopping the M33 does not stop the sensor,
	 * and standby keeps the FIFO (p. 13), so it is full and its Overrun bit is set. Reading the
	 * FIFO empty clears Overrun (p. 20); otherwise the first buffer would be reported bad.
	 */
	for (int i = 0; i < old_entries; i++) {
		if (adxl345_read_xyz(&x, &y, &z) != 0) {
			printk("SPI: read failed\n");
			return false;
		}
	}

	if (write_reg(ADXL345_REG_DATA_FORMAT, ADXL345_DATA_FORMAT) != 0 ||
	    write_reg(ADXL345_REG_FIFO_CTL, ADXL345_FIFO_STREAM_16) != 0 ||
	    write_reg(ADXL345_REG_BW_RATE, ADXL345_BW_RATE) != 0 ||
	    write_reg(ADXL345_REG_POWER_CTL, ADXL345_MEASURE) != 0) {
		printk("SPI: write failed\n");
		return false;
	}

	if (read_reg(ADXL345_REG_DATA_FORMAT, &format) != 0 ||
	    read_reg(ADXL345_REG_FIFO_CTL, &fifo) != 0 ||
	    read_reg(ADXL345_REG_BW_RATE, &rate) != 0 ||
	    read_reg(ADXL345_REG_POWER_CTL, &power) != 0) {
		printk("SPI: read-back failed\n");
		return false;
	}

	printk("DATA_FORMAT = 0x%02X, FIFO_CTL = 0x%02X, BW_RATE = 0x%02X, POWER_CTL = 0x%02X\n",
	       format, fifo, rate, power);
	return (format == ADXL345_DATA_FORMAT) && (fifo == ADXL345_FIFO_STREAM_16) &&
	       (rate == ADXL345_BW_RATE) && (power == ADXL345_MEASURE);
}

bool adxl345_init(void)
{
	uint8_t devid = 0;

	/* The SPI1 driver's init ran at boot; check that it succeeded. */
	if (!spi_is_ready_dt(&accel)) {
		printk("SPI: not ready\n");
		return false;
	}

	/* The only real proof that a sensor is there: a transfer "succeeds" even with no wires. */
	if (read_reg(ADXL345_REG_DEVID, &devid) != 0) {
		printk("SPI: transfer failed\n");
		return false;
	}
	printk("DEVID = 0x%02X (expected 0x%02X)\n", devid, ADXL345_DEVID);
	if (devid != ADXL345_DEVID) {
		return false;
	}

	return start_measuring();
}

bool adxl345_enable_watermark(void)
{
	/*
	 * INT_MAP = 0: every interrupt to INT1. Then INT_ENABLE bit 1 = 1: only the watermark drives
	 * the pin. In that order (p. 26: configure interrupts before enabling their outputs).
	 */
	if (write_reg(ADXL345_REG_INT_MAP, 0x00) != 0 ||
	    write_reg(ADXL345_REG_INT_ENABLE, ADXL345_WATERMARK) != 0) {
		printk("INT1: sensor setup failed\n");
		return false;
	}
	return true;
}

int adxl345_fifo_entries(uint8_t *entries)
{
	uint8_t status = 0;
	int err = read_reg(ADXL345_REG_FIFO_STATUS, &status);

	/* Bits 5:0 = entries; bit 7 is the trigger flag, not used. */
	*entries = status & 0x3F;
	return err;
}

int adxl345_overrun(bool *overrun)
{
	uint8_t source = 0;
	int err = read_reg(ADXL345_REG_INT_SOURCE, &source);

	*overrun = (source & ADXL345_OVERRUN) != 0;
	return err;
}

int adxl345_read_xyz(int16_t *x, int16_t *y, int16_t *z)
{
	/*
	 * The 6 data registers (X, Y, Z, 2 bytes each) in one transfer: byte 1 = read + multi + 0x32,
	 * then 6 more bytes for the answers. One transfer, so all three axes come from the same
	 * sample. With the FIFO on, each call takes out the oldest waiting sample. CS goes high at the
	 * end of each transfer: above 1.6 MHz SPI the FIFO needs CS high between two reads, so that
	 * 5 µs pass before the next read (p. 21). How long CS stays high is not measured yet.
	 */
	uint8_t tx[7] = { ADXL345_READ | ADXL345_MULTI | ADXL345_REG_DATAX0 };
	uint8_t rx[7];

	const struct spi_buf tx_buf = { .buf = tx, .len = sizeof(tx) };
	const struct spi_buf rx_buf = { .buf = rx, .len = sizeof(rx) };
	const struct spi_buf_set tx_set = { .buffers = &tx_buf, .count = 1 };
	const struct spi_buf_set rx_set = { .buffers = &rx_buf, .count = 1 };

	int err = spi_transceive_dt(&accel, &tx_set, &rx_set);

	/* rx = junk, X0, X1, Y0, Y1, Z0, Z1. */
	*x = to_raw_units(rx[1], rx[2]);
	*y = to_raw_units(rx[3], rx[4]);
	*z = to_raw_units(rx[5], rx[6]);
	return err;
}
