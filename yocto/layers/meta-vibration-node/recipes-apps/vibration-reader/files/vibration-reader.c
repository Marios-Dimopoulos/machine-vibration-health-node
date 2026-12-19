// SPDX-License-Identifier: MIT
// Spectrum reader: reads the spectra the M33 sends over RPMsg. For now it asks for one spectrum,
// receives its 27 messages and prints what part 0 says about it.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "spectrum_message.h"

// The M33's channel "rpmsg-raw", as rpmsg_char shows it. It exists only while the M33 runs.
#define RPMSG_DEVICE "/dev/rpmsg0"

// SAMPLES_PER_AXIS comes from spectrum_message.h, the same value the M33 was built with. Part 0
// says how many samples the spectrum came from, and receive_spectrum() checks it, in case the
// firmware running was built with a different header than this program.
#define SPECTRUM_BINS (SAMPLES_PER_AXIS / 2 + 1)
#define SPECTRUM_FLOATS (3 * SPECTRUM_BINS)
// Data messages per spectrum, rounded up: 3075 / 122 = 25.2, so 26.
#define DATA_MESSAGES ((SPECTRUM_FLOATS + FLOATS_PER_MESSAGE - 1) / FLOATS_PER_MESSAGE)

// One spectrum, put back together from its 27 messages. Everything after receiving works on this.
struct spectrum {
    uint32_t spectrum_number;
    float sample_rate_hz;          // measured on the M33; bin k is k x rate / SAMPLES_PER_AXIS
    uint32_t dropped_samples_total;
    uint32_t bad_buffers_total;
    float amplitude_mg[3][SPECTRUM_BINS]; // X, Y, Z, bins 0 to N/2, as spectrum_mg on the M33
};

// Reads messages until one spectrum is complete, part 0 to part 26 in order, each with the right
// length and the same spectrum number (ADR-0014). Anything else is reported and dropped, and it
// waits for the next part 0, which always starts a new spectrum. Returns 0 with a complete
// spectrum, or -1 if read() failed, with the reason in errno. Waits as long as no message comes.
static int receive_spectrum(int fd, struct spectrum *spectrum)
{
    uint8_t message[SPECTRUM_MESSAGE_MAX_BYTES];
    int expected_part = 0; // 0 = waiting for a part 0
    // The 3 rows back to back: X, Y, Z as one list of 3075 floats, as the M33 sends them.
    float *all_floats = &spectrum->amplitude_mg[0][0];

    while (1) {
        // One read() is one whole message, the oldest in rpmsg_char's queue. A longer one would be
        // cut to the buffer's size, so the buffer holds the largest message there is.
        ssize_t length = read(fd, message, sizeof(message));
        if (length < 0) {
            return -1;
        }

        // Copied out rather than read through a cast pointer: the byte buffer is not guaranteed
        // to be aligned for the struct's 4-byte fields.
        struct spectrum_message_header header;
        if (length < (ssize_t)sizeof(header)) {
            fprintf(stderr, "message of %zd bytes, shorter than a header: dropped\n", length);
            expected_part = 0;
            continue;
        }
        memcpy(&header, message, sizeof(header));

        // Part 0 starts a new spectrum, whatever came before it.
        if (header.part_number == 0) {
            if (expected_part != 0) {
                fprintf(stderr, "spectrum %u incomplete: part %d expected, part 0 of %u arrived\n",
                        spectrum->spectrum_number, expected_part, header.spectrum_number);
            }
            expected_part = 0;

            struct spectrum_information_message information_message;
            if (length != (ssize_t)sizeof(information_message)) {
                fprintf(stderr, "spectrum %u: part 0 of %zd bytes, %zu expected: dropped\n",
                        header.spectrum_number, length, sizeof(information_message));
                continue;
            }
            memcpy(&information_message, message, sizeof(information_message));

            if (information_message.information.samples_per_axis != SAMPLES_PER_AXIS) {
                fprintf(stderr, "spectrum %u: %u samples per axis, %d expected: dropped\n",
                        header.spectrum_number, information_message.information.samples_per_axis,
                        SAMPLES_PER_AXIS);
                continue;
            }

            spectrum->spectrum_number = header.spectrum_number;
            spectrum->sample_rate_hz = information_message.information.sample_rate_hz;
            spectrum->dropped_samples_total = information_message.information.dropped_samples_total;
            spectrum->bad_buffers_total = information_message.information.bad_buffers_total;
            expected_part = 1;
            continue;
        }

        // A data message: only the next part of the spectrum part 0 started.
        if (expected_part == 0) {
            continue; // still waiting for a part 0, already reported
        }
        if (header.part_number != expected_part ||
            header.spectrum_number != spectrum->spectrum_number) {
            fprintf(stderr, "spectrum %u: part %d expected, part %u of %u arrived: dropped\n",
                    spectrum->spectrum_number, expected_part, header.part_number,
                    header.spectrum_number);
            expected_part = 0;
            continue;
        }

        // This part's floats: the next 122, or what is left (25) in the last part; the same
        // arithmetic as send_spectrum() on the M33.
        int first_float_index = (expected_part - 1) * FLOATS_PER_MESSAGE;
        int floats_in_part = SPECTRUM_FLOATS - first_float_index;
        if (floats_in_part > FLOATS_PER_MESSAGE) {
            floats_in_part = FLOATS_PER_MESSAGE;
        }
        size_t data_bytes = floats_in_part * sizeof(float);

        if (length != (ssize_t)(sizeof(header) + data_bytes)) {
            fprintf(stderr, "spectrum %u: part %d of %zd bytes, %zu expected: dropped\n",
                    spectrum->spectrum_number, expected_part, length,
                    sizeof(header) + data_bytes);
            expected_part = 0;
            continue;
        }
        memcpy(&all_floats[first_float_index], message + sizeof(header), data_bytes);

        if (expected_part == DATA_MESSAGES) {
            return 0; // complete
        }
        expected_part++;
    }
}

int main(void)
{
    // Read and write: only one program at a time can open it (EBUSY otherwise), so the same
    // program writes the requests and reads the spectra.
    int fd = open(RPMSG_DEVICE, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "open %s: %s\n", RPMSG_DEVICE, strerror(errno));
        return 1;
    }

    // One write() is one RPMsg message. Sent without the string's ending '\0': the M33 accepts
    // exactly "next" (or "next\n").
    const char next_command[] = "next";
    const size_t next_length = strlen(next_command);

    // rpmsg_char sends a whole message or fails, so a short count does not happen here and any
    // other result is an error, with its reason in errno.
    if (write(fd, next_command, next_length) != (ssize_t)next_length) {
        fprintf(stderr, "write next: %s\n", strerror(errno));
        close(fd);
        return 1;
    }

    // About 12 KB: fine on the stack here (Linux gives a program 8 MB by default, unlike the M33's
    // 2 KB thread stacks).
    struct spectrum spectrum;
    if (receive_spectrum(fd, &spectrum) != 0) {
        fprintf(stderr, "read %s: %s\n", RPMSG_DEVICE, strerror(errno));
        close(fd);
        return 1;
    }

    printf("spectrum %u: %.1f Hz, %d samples per axis, dropped %u, bad %u\n",
           spectrum.spectrum_number, spectrum.sample_rate_hz, SAMPLES_PER_AXIS,
           spectrum.dropped_samples_total, spectrum.bad_buffers_total);

    close(fd);
    return 0;
}
