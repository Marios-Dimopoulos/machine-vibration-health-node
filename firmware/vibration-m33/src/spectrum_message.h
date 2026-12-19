#ifndef SPECTRUM_MESSAGE_H
#define SPECTRUM_MESSAGE_H

#include <stdint.h>

/*
 * The messages that carry one spectrum from the M33 to Linux over RPMsg (ADR-0014): part 0 with
 * the information, then parts 1 to 26 with the amplitudes of bins 0 to N/2 of X, then Y, then Z.
 *
 * The raw bytes of these structs are what Linux receives, so their layout is the protocol. Only
 * fixed-size types (never int, long or pointers, whose size differs between the 32-bit M33 and
 * the 64-bit A35), the 4-byte fields first, and the end padding written out as spare bytes: then
 * the compiler adds no hidden padding, and the checks below prove it. Both cores are
 * little-endian with IEEE 754 floats, so no byte swapping is needed. Standard C only, so the
 * Linux program can use the same file.
 */

/*
 * Samples per axis in one buffer, and the size of the FFT: a power of 2 from 32 to 4096
 * (CMSIS-DSP, checked by the M33 at start-up). A spectrum has SAMPLES_PER_AXIS / 2 + 1 bins per
 * axis, so this number decides how many floats a spectrum is and where X ends and Y begins. The
 * M33 fills its buffers with it and Linux reads the floats with it; part 0 carries it too, so a
 * firmware and a Linux program built with different values notice it. At 3200 Hz: one buffer
 * every 0.64 s, bins of 3200 / 2048 = 1.56 Hz; the sensor runs a little fast (about 3243 Hz
 * measured), so in practice 0.63 s and 1.58 Hz.
 */
#define SAMPLES_PER_AXIS	2048

/* One RPMsg message carries at most 496 bytes (a 512-byte slot minus RPMsg's 16-byte header). */
#define SPECTRUM_MESSAGE_MAX_BYTES	496

/* Floats after the header in a data message: (496 - 8) / 4. */
#define FLOATS_PER_MESSAGE	122

/* At the start of every message, 8 bytes. */
struct spectrum_message_header {
	uint32_t spectrum_number;	/* counts up from 0 at each start of the M33 firmware */
	uint8_t part_number;		/* 0 = information, 1 to 26 = data */
	uint8_t spare[3];		/* 0; the 4-byte boundary for the floats that follow */
};

/* Part 0, after the header: what Linux needs to use the spectrum. 16 bytes. */
struct spectrum_information {
	float sample_rate_hz;		/* measured for this buffer; bin k is k x rate / samples */
	uint32_t samples_per_axis;	/* N, 2048 today */
	uint32_t dropped_samples_total;	/* since start-up */
	uint32_t bad_buffers_total;	/* since start-up; a bad buffer is never sent */
};

/* Part 0: 8 + 16 = 24 bytes. */
struct spectrum_information_message {
	struct spectrum_message_header header;
	struct spectrum_information information;
};

/*
 * Parts 1 to 26: 8 + 122 x 4 = 496 bytes. Part p holds floats (p - 1) x 122 onwards of the 3075
 * (X bins 0-1024, then Y, then Z); the last part is sent with only its first 25 floats.
 */
struct spectrum_data_message {
	struct spectrum_message_header header;
	float amplitude_mg[FLOATS_PER_MESSAGE];
};

/* The layout is the protocol: stop the build if a struct is not exactly these bytes. */
_Static_assert(sizeof(struct spectrum_message_header) == 8,
	       "spectrum_message_header must be 8 bytes (ADR-0014)");
_Static_assert(sizeof(struct spectrum_information_message) == 24,
	       "spectrum_information_message must be 24 bytes (ADR-0014)");
_Static_assert(sizeof(struct spectrum_data_message) == SPECTRUM_MESSAGE_MAX_BYTES,
	       "spectrum_data_message must fill one RPMsg message, 496 bytes (ADR-0014)");

#endif
