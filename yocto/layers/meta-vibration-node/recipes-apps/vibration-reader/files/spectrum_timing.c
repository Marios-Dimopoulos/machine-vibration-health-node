// Timing of each spectrum (see spectrum_timing.h).
#include <stdio.h>
#include <string.h>

#include "spectrum_timing.h"

// CLOCK_MONOTONIC only moves forward at a steady rate; the date clock can jump (NTP).
static void read_clock(struct timespec *time)
{
    clock_gettime(CLOCK_MONOTONIC, time);
}

// Microseconds from one clock reading to a later one.
static long elapsed_us(const struct timespec *from, const struct timespec *to)
{
    return (to->tv_sec - from->tv_sec) * 1000000L + (to->tv_nsec - from->tv_nsec) / 1000;
}

void spectrum_timing_reset(struct spectrum_timing *timing)
{
    memset(timing, 0, sizeof(*timing));
}

void spectrum_timing_mark_received(struct spectrum_timing *timing)
{
    timing->previous_received_time = timing->received_time;
    read_clock(&timing->received_time);
    timing->received_count++;
}

void spectrum_timing_mark_requested(struct spectrum_timing *timing)
{
    read_clock(&timing->requested_time);
}

void spectrum_timing_mark_work_done(struct spectrum_timing *timing)
{
    read_clock(&timing->work_done_time);
}

void spectrum_timing_print(struct spectrum_timing *timing)
{
    long next_after_us = elapsed_us(&timing->received_time, &timing->requested_time);
    if (next_after_us > timing->max_next_after_us) {
        timing->max_next_after_us = next_after_us;
    }

    // total: the whole pass for this spectrum, from receiving it to the end of the work on it.
    printf("  next after %ld us (max %ld us), work %ld us, total %ld us", next_after_us,
           timing->max_next_after_us,
           elapsed_us(&timing->requested_time, &timing->work_done_time),
           elapsed_us(&timing->received_time, &timing->work_done_time));

    if (timing->received_count > 1) {
        printf(", since previous %ld ms",
               elapsed_us(&timing->previous_received_time, &timing->received_time) / 1000);
    }
}
