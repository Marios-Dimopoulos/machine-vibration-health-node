#ifndef TIMING_H
#define TIMING_H

#include <stdint.h>

/*
 * Measuring how long something takes, with the M33's cycle counter (k_cycle_get_32(), 300 cycles
 * per µs). Take a reading before and after, add the difference with timing_add(), and read the
 * average and the worst case with timing_summary().
 */

/* The times added so far, in CPU cycles. */
struct timing_stats {
	uint64_t sum_cycles;	/* 64 bits: a 32-bit sum of long runs would overflow within hours */
	uint32_t max_cycles;	/* the longest single time */
	uint32_t count;		/* how many times were added */
};

/* The result, in µs. */
struct timing_result {
	uint32_t avg_us;
	uint32_t max_us;	/* the longest single time */
};

/* Start over: no times added. */
void timing_reset(struct timing_stats *s);

/* Add one time, in cycles (after - before; unsigned, so right across a counter wrap). */
void timing_add(struct timing_stats *s, uint32_t cycles);

/* The average and the worst case so far, in µs. All 0 if nothing was added. */
struct timing_result timing_summary(const struct timing_stats *s);

#endif
