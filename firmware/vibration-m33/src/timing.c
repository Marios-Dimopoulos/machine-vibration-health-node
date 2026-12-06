#include <zephyr/kernel.h>

#include "timing.h"

void timing_reset(struct timing_stats *s)
{
	*s = (struct timing_stats){ 0 };
}

void timing_add(struct timing_stats *s, uint32_t cycles)
{
	s->sum_cycles += cycles;
	s->count++;
	if (cycles > s->max_cycles) {
		s->max_cycles = cycles;
	}
}

struct timing_result timing_summary(const struct timing_stats *s)
{
	struct timing_result r = { 0 };

	if (s->count > 0) {
		r.avg_us = k_cyc_to_us_floor32((uint32_t)(s->sum_cycles / s->count));
		r.max_us = k_cyc_to_us_floor32(s->max_cycles);
	}
	return r;
}
