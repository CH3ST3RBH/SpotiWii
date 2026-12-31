#include "resample.h"
#include <cmath>

// Each output sample is a weighted sum of the 16 input samples around it,
// using a Blackman-windowed sinc that keeps sound below about 20 kHz.
Resampler::Resampler() {
	const float pi = 3.14159265f, cutoff = 0.92f;
	for (int phase = 0; phase < UP; phase++) {
		float total = 0;
		for (int tap = 0; tap < TAPS; tap++) {
			float x = tap - (TAPS / 2 - 1) - (float)phase / UP;
			float sinc = x == 0 ? cutoff : sinf(pi * x * cutoff) / (pi * x);
			float turn = 2 * pi * (x + TAPS / 2) / TAPS;
			float window = 0.42f - 0.5f * cosf(turn) + 0.08f * cosf(2 * turn);
			weights_[phase][tap] = sinc * window;
			total += sinc * window;
		}
		for (float &weight : weights_[phase])
			weight /= total;
	}
	reset();
}

void Resampler::reset() {
	waiting_.assign((TAPS / 2 - 1) * 2, 0);
	phase_ = 0;
}

static int16_t to_sample(float value) {
	if (value > 32767) return 32767;
	if (value < -32768) return -32768;
	return (int16_t)lrintf(value);
}

void Resampler::run(const int16_t *in, int frames, std::vector<int16_t> &out) {
	waiting_.insert(waiting_.end(), in, in + frames * 2);
	size_t at = 0;
	while (at + TAPS * 2 <= waiting_.size()) {
		const int16_t *from = &waiting_[at];
		const float *weight = weights_[phase_];
		float left = 0, right = 0;
		for (int tap = 0; tap < TAPS; tap++) {
			left += from[tap * 2] * weight[tap];
			right += from[tap * 2 + 1] * weight[tap];
		}
		out.push_back(to_sample(left));
		out.push_back(to_sample(right));
		phase_ += DOWN;
		if (phase_ >= UP) {
			phase_ -= UP;
			at += 2;
		}
	}
	waiting_.erase(waiting_.begin(), waiting_.begin() + at);
}
