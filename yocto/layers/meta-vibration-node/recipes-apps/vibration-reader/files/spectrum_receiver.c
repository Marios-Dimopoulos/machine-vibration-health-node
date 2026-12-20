// Asking the M33 for a spectrum and receiving its messages (see spectrum_receiver.h).
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "spectrum_message.h"
#include "spectrum_receiver.h"

// Data messages per spectrum, rounded up: 3075 / 122 = 25.2, so 26.
#define DATA_MESSAGES ((SPECTRUM_FLOATS + FLOATS_PER_MESSAGE - 1) / FLOATS_PER_MESSAGE)

int request_spectrum(int fd)
{
    // One write() is one RPMsg message. Sent without the string's ending '\0': the M33 accepts
    // exactly "next" (or "next\n").
    const char next_command[] = "next";
    const size_t next_length = strlen(next_command);

    // rpmsg_char sends a whole message or fails, so a short count does not happen here and any
    // other result is an error, with its reason in errno.
    if (write(fd, next_command, next_length) != (ssize_t)next_length) {
        return -1;
    }
    return 0;
}

int receive_spectrum(int fd, struct spectrum *spectrum)
{
    uint8_t message[SPECTRUM_MESSAGE_MAX_BYTES];
    int expected_part = 0; // 0 = waiting for a part 0
    // The 3 rows back to back: X, Y, Z as one list of 3075 floats, as the M33 sends them.
    float *all_floats = &spectrum->amplitude_mg[0][0];

    while (1) {
        // Wait for a message, but not forever: if a spectrum never completes, the M33 (which sends
        // only after a "next") and this program would otherwise wait for each other forever.
        // rpmsg_char reports the device readable as soon as a message is in its queue. If the M33
        // is gone, poll() returns POLLERR at once (counted as 1) and the read() below fails with
        // EPIPE (rpmsg_char.c, lines 210-211 and 298-299, kernel 6.6.129).
        struct pollfd rpmsg_device_watch = { .fd = fd, .events = POLLIN };
        int message_waiting = poll(&rpmsg_device_watch, 1, SPECTRUM_TIMEOUT_MS);
        if (message_waiting < 0) {
            return -1;
        }
        if (message_waiting == 0) {
            if (expected_part != 0) {
                fprintf(stderr, "spectrum %u incomplete: part %d never arrived\n",
                        spectrum->spectrum_number, expected_part);
            }
            errno = ETIMEDOUT;
            return -1;
        }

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

            // The firmware running may have been built with a different spectrum_message.h than
            // this program: its floats could not be read correctly.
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
