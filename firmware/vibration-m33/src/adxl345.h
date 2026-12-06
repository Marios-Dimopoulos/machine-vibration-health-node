#ifndef ADXL345_H
#define ADXL345_H

#include <stdbool.h>
#include <stdint.h>

/*
 * With DATA_FORMAT = 0x01 (set in adxl345.c): +-4 g, 10-bit, 128 raw units per g typical
 * (the datasheet calls a raw unit "LSB": 128 LSB/g). Changes with the range.
 */
#define ADXL345_RAW_UNITS_PER_G	128

/*
 * Check the SPI bus and the chip's ID, then start measuring into the FIFO (stream mode, watermark
 * 16; rate and range in adxl345.c). false if any step fails.
 */
bool adxl345_init(void);

/*
 * Send the watermark interrupt (16 or more samples waiting in the FIFO) to the INT1 pin and turn it
 * on. Call after the M33 listens on INT1.
 */
bool adxl345_enable_watermark(void);

/* How many samples wait in the FIFO (0 to 32). Returns 0 if the SPI transfer ran. */
int adxl345_fifo_entries(uint8_t *entries);

/*
 * Whether samples were lost because the FIFO was full (the Overrun bit). Reading the FIFO clears
 * it (ADXL345 Rev. G, p. 20), so check it before emptying the FIFO. Returns 0 if the SPI transfer
 * ran.
 */
int adxl345_overrun(bool *overrun);

/*
 * Read one sample, X, Y, Z in raw units: the oldest one waiting in the FIFO.
 * Returns 0 if the SPI transfer ran (which does not prove that the sensor answered).
 */
int adxl345_read_xyz(int16_t *x, int16_t *y, int16_t *z);

#endif
