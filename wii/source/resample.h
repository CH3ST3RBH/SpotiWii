// Turns 44.1 kHz stereo sound into the 48 kHz the Wii plays.
#pragma once
#include <cstdint>
#include <vector>

class Resampler {
public:
	Resampler();
	void reset();
	// Adds the converted samples to out. frames counts left-right pairs.
	void run(const int16_t *in, int frames, std::vector<int16_t> &out);

private:
	static constexpr int UP = 160, DOWN = 147, TAPS = 16;
	float weights_[UP][TAPS];
	std::vector<int16_t> waiting_; // input not used up yet
	int phase_ = 0;
};
