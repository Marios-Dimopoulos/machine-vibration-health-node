// SPDX-License-Identifier: MIT
// Spectrum reader: reads the spectra the M33 sends over RPMsg. Without arguments it runs until
// stopped (Ctrl+C): it asks for each spectrum, receives it and prints what part 0 says about it,
// its peaks as a check and its timing. "--save <file>" takes one spectrum, writes it to that file
// as CSV and exits. main() holds only the flow; the work is in the other files.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "peaks.h"
#include "spectrum.h"
#include "spectrum_csv.h"
#include "spectrum_receiver.h"

// The M33's channel "rpmsg-raw", as rpmsg_char shows it. It exists only while the M33 runs.
#define RPMSG_DEVICE "/dev/rpmsg0"

// Microseconds from one clock reading to a later one.
static long elapsed_us(const struct timespec *from, const struct timespec *to)
{
    return (to->tv_sec - from->tv_sec) * 1000000L + (to->tv_nsec - from->tv_nsec) / 1000;
}

static void print_spectrum(const struct spectrum *spectrum)
{
    printf("spectrum %u: %.1f Hz, %d samples per axis, dropped %u, bad %u\n",
           spectrum->spectrum_number, spectrum->sample_rate_hz, SAMPLES_PER_AXIS,
           spectrum->dropped_samples_total, spectrum->bad_buffers_total);

    // Debugging check, to remove once the transfer is trusted: compare with the M33 console.
    print_peaks(spectrum);
}

// One spectrum, saved as CSV. Returns 0, or 1 after printing the error.
static int save_one_spectrum(int fd, const char *save_path)
{
    // About 12 KB: fine on the stack here (Linux gives a program 8 MB by default, unlike the M33's
    // 2 KB thread stacks).
    struct spectrum spectrum;

    if (request_spectrum(fd) != 0) {
        fprintf(stderr, "write next: %s\n", strerror(errno));
        return 1;
    }
    if (receive_spectrum(fd, &spectrum) != 0) {
        if (errno == ETIMEDOUT) {
            fprintf(stderr, "no spectrum within %d ms\n", SPECTRUM_TIMEOUT_MS);
        } else {
            fprintf(stderr, "read %s: %s\n", RPMSG_DEVICE, strerror(errno));
        }
        return 1;
    }
    print_spectrum(&spectrum);

    if (save_spectrum_csv(&spectrum, save_path) != 0) {
        fprintf(stderr, "save %s: %s\n", save_path, strerror(errno));
        return 1;
    }
    printf("saved %s\n", save_path);
    return 0;
}

// Every spectrum, until stopped. Returns only on an error, 1 after printing it.
static int read_spectra(int fd)
{
    struct spectrum spectrum;

    // Timing, temporary: to check that Linux always asks in time and no buffer is skipped.
    // CLOCK_MONOTONIC only moves forward at a steady rate; the date clock can jump (NTP).
    struct timespec complete_time, next_time, work_done_time, previous_complete_time;
    long max_next_after_us = 0;
    uint32_t previous_number = 0;
    uint32_t skipped_total = 0;
    int have_previous = 0;

    if (request_spectrum(fd) != 0) {
        fprintf(stderr, "write next: %s\n", strerror(errno));
        return 1;
    }

    while (1) {
        if (receive_spectrum(fd, &spectrum) != 0) {
            if (errno != ETIMEDOUT) {
                fprintf(stderr, "read %s: %s\n", RPMSG_DEVICE, strerror(errno));
                return 1;
            }
            // Nothing for a while: ask again. Harmless if the M33 still holds the request (several
            // "next" before one FFT give one spectrum); it ends the wait if the M33 already sent
            // a spectrum that never arrived whole.
            fprintf(stderr, "no message for %d ms, asking again\n", SPECTRUM_TIMEOUT_MS);
            if (request_spectrum(fd) != 0) {
                fprintf(stderr, "write next: %s\n", strerror(errno));
                return 1;
            }
            continue;
        }
        clock_gettime(CLOCK_MONOTONIC, &complete_time);

        // Ask for the next spectrum at once, before any work on this one: the M33 needs the
        // request before its next FFT ends (about 630 ms from now), and the work must not use up
        // that time. If the work is ever slower, the next spectrum waits in the kernel's queue.
        if (request_spectrum(fd) != 0) {
            fprintf(stderr, "write next: %s\n", strerror(errno));
            return 1;
        }
        clock_gettime(CLOCK_MONOTONIC, &next_time);

        // The M33 numbers every full buffer, so a jump means buffers finished while no request
        // was waiting (ADR-0017).
        if (have_previous && spectrum.spectrum_number > previous_number + 1) {
            uint32_t skipped = spectrum.spectrum_number - previous_number - 1;
            skipped_total += skipped;
            fprintf(stderr, "skipped %u spectra (%u in total)\n", skipped, skipped_total);
        }

        print_spectrum(&spectrum);
        clock_gettime(CLOCK_MONOTONIC, &work_done_time);

        long next_after_us = elapsed_us(&complete_time, &next_time);
        if (next_after_us > max_next_after_us) {
            max_next_after_us = next_after_us;
        }
        printf("  next after %ld us (max %ld us), work %ld us", next_after_us, max_next_after_us,
               elapsed_us(&next_time, &work_done_time));
        if (have_previous) {
            printf(", since previous %ld ms",
                   elapsed_us(&previous_complete_time, &complete_time) / 1000);
        }
        printf(", skipped %u\n", skipped_total);

        previous_number = spectrum.spectrum_number;
        previous_complete_time = complete_time;
        have_previous = 1;
    }
}

int main(int argc, char *argv[])
{
    // argv[0] is the program's name. No argument: run until stopped. "--save <file>": one spectrum.
    const char *save_path = NULL;
    if (argc == 3 && strcmp(argv[1], "--save") == 0) {
        save_path = argv[2];
    } else if (argc != 1) {
        fprintf(stderr, "usage: %s [--save <file.csv>]\n", argv[0]);
        return 1;
    }

    // Read and write: only one program at a time can open it (EBUSY otherwise), so the same
    // program writes the requests and reads the spectra.
    int fd = open(RPMSG_DEVICE, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "open %s: %s\n", RPMSG_DEVICE, strerror(errno));
        return 1;
    }

    // Ctrl+C ends the program inside read_spectra(); the kernel then closes fd itself.
    int status = (save_path != NULL) ? save_one_spectrum(fd, save_path) : read_spectra(fd);
    close(fd);
    return status;
}
