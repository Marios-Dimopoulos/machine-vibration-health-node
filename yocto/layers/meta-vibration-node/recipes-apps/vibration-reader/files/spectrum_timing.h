// Timing of each spectrum in the reader's loop: how fast "next" goes out after a spectrum arrives,
// how long the work on it takes, and how far apart spectra arrive. Temporary: to check that Linux
// always asks in time. The loop marks three moments per spectrum, then prints the result.
#ifndef SPECTRUM_TIMING_H
#define SPECTRUM_TIMING_H

#include <time.h>

struct spectrum_timing {
    struct timespec received_time;          // receive_spectrum() returned a whole spectrum
    struct timespec requested_time;         // the "next" for the following one was sent
    struct timespec work_done_time;         // the work on this spectrum ended
    struct timespec previous_received_time; // received_time of the spectrum before
    unsigned long received_count;           // spectra marked so far; "since previous" needs 2
    long max_next_after_us;                 // the longest received → requested so far
};

// Start over: nothing marked.
void spectrum_timing_reset(struct spectrum_timing *timing);

// Mark the three moments, in this order, once per spectrum.
void spectrum_timing_mark_received(struct spectrum_timing *timing);
void spectrum_timing_mark_requested(struct spectrum_timing *timing);
void spectrum_timing_mark_work_done(struct spectrum_timing *timing);

// Prints "  next after .. us (max .. us), work .. us, total .. us, since previous .. ms" without a
// newline, so the caller can add to the line.
void spectrum_timing_print(struct spectrum_timing *timing);

#endif
