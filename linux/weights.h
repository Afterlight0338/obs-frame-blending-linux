/* How much of a frame each picture gets: the share of the frame's window it
 * was on screen for. No capture-rate setting or phase locking is needed, as
 * any refresh rate against any OBS rate gives weights that sum to 1. */
#pragma once
#include <math.h>
#include <stdint.h>

enum { BLEND_EVEN = 0, BLEND_SOFT = 1 };

/* Even looks at the frame's own time; Soft fades into the frame either side.
 * `strength` stretches that, in percent. */
static inline uint64_t window_length(int shape, int strength, uint64_t period)
{
	return (shape == BLEND_SOFT ? period * 2 : period) * strength / 100;
}

/* Share of the window before `t`, 0 to 1 (Soft: a raised cosine's integral). */
static inline double share_before(int shape, uint64_t t, uint64_t start, uint64_t length)
{
	if (t <= start)
		return 0.0;
	if (t >= start + length)
		return 1.0;
	double u = (double)(t - start) / (double)length;
	return shape == BLEND_SOFT ? u - sin(2.0 * M_PI * u) / (2.0 * M_PI) : u;
}

static inline double picture_weight(int shape, uint64_t from, uint64_t to, uint64_t start, uint64_t length)
{
	return share_before(shape, to, start, length) - share_before(shape, from, start, length);
}
