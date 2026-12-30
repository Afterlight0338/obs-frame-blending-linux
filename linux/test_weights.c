#include <assert.h>
#include <stdio.h>
#include "weights.h"
int main(void)
{
	const uint64_t period = 16666667;
	for (int shape = 0; shape < 2; shape++) {
		uint64_t len = window_length(shape, period);
		for (int hz = 24; hz <= 500; hz += 7) {
			uint64_t step = 1000000000ull / hz, start = 1000000000ull;
			double sum = 0;
			for (uint64_t t = start - step + 12345; t < start + len; t += step) {
				double w = picture_weight(shape, t, t + step, start, len);
				assert(w >= 0);
				sum += w;
			}
			assert(fabs(sum - 1) < 1e-9);
		}
		/* A moment on screen counts the same in total over all frames. */
		double total = 0;
		for (int k = 0; k < 8; k++)
			total += picture_weight(shape, 70000000, 71000000, k * period, len) * len / 1e6;
		assert(shape == BLEND_SOFT ? fabs(total - 2) < 0.02 : fabs(total - 1) < 1e-6);
	}
	/* 240 Hz at 60 fps, aligned: four equal pictures. */
	assert(fabs(picture_weight(BLEND_EVEN, 4, 8, 0, 16) - 0.25) < 1e-12);
	puts("weights ok");
}
