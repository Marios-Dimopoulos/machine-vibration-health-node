// SPDX-License-Identifier: MIT
// Spectrum reader: reads the spectra the M33 sends over RPMsg. For now it asks for one spectrum,
// receives its 27 messages, prints what part 0 says about it and, as a check, its peaks; with
// "--save <file>" it also writes the spectrum to that file as CSV. main() holds only the flow; the
// work is in the other files.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "peaks.h"
#include "spectrum.h"
#include "spectrum_csv.h"
#include "spectrum_receiver.h"

// The M33's channel "rpmsg-raw", as rpmsg_char shows it. It exists only while the M33 runs.
#define RPMSG_DEVICE "/dev/rpmsg0"

int main(int argc, char *argv[])
{
    // argv[0] is the program's name. No argument: print only. "--save <file>": also save.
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

    if (request_spectrum(fd) != 0) {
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

    // Debugging check, to remove once the transfer is trusted: compare with the M33 console.
    print_peaks(&spectrum);

    // The device is not needed any more: closed before writing the file.
    close(fd);

    if (save_path != NULL) {
        if (save_spectrum_csv(&spectrum, save_path) != 0) {
            fprintf(stderr, "save %s: %s\n", save_path, strerror(errno));
            return 1;
        }
        printf("saved %s\n", save_path);
    }
    return 0;
}
