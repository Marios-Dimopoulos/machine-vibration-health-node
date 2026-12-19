// SPDX-License-Identifier: MIT
// Spectrum reader: reads the spectra the M33 sends over RPMsg. For now only a skeleton, which
// proves that the M33's message header builds on Linux and that the program reaches the board.
#include <stdio.h>

#include "spectrum_message.h"

int main(void)
{
    // The same sizes as on the M33 (8, 24, 496): the header's _Static_asserts already stop the
    // build otherwise, and printing them shows it on the board.
    printf("header %zu, information message %zu, data message %zu bytes\n",
           sizeof(struct spectrum_message_header),
           sizeof(struct spectrum_information_message),
           sizeof(struct spectrum_data_message));
    return 0;
}
