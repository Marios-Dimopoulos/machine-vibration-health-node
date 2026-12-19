// SPDX-License-Identifier: MIT
// Spectrum reader: reads the spectra the M33 sends over RPMsg. For now it opens the M33's channel
// and asks for one spectrum; reading it comes next.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "spectrum_message.h"

// The M33's channel "rpmsg-raw", as rpmsg_char shows it. It exists only while the M33 runs.
#define RPMSG_DEVICE "/dev/rpmsg0"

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

    printf("asked the M33 for a spectrum\n");
    close(fd);
    return 0;
}
