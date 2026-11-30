#ifndef ADXL345_H
#define ADXL345_H

#include <stdbool.h>
#include <stdint.h>

/*
 * With DATA_FORMAT = 0x00 (set in adxl345.c): +-2 g, 10-bit, 256 counts per g typical
 * (ADXL345 Rev. G, p. 3).
 */
#define ADXL345_COUNTS_PER_G	256

/* Check the SPI bus and the chip's ID, then start measuring at 100 Hz. false if any step fails. */
bool adxl345_init(void);

/* Send DATA_READY to the INT1 pin and turn it on. Call after the M33 listens on INT1. */
bool adxl345_enable_data_ready(void);

/*
 * Read one sample, X, Y, Z in counts. This also clears DATA_READY, so INT1 goes low again.
 * Returns 0 if the SPI transfer ran (which does not prove that the sensor answered).
 */
int adxl345_read_xyz(int16_t *x, int16_t *y, int16_t *z);

#endif
