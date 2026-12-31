// The parts of the app that don't need a Wii. Run with tests/run_code_tests.sh.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "../source/resample.h"
#include "../source/ring.h"
#include "../source/text.h"

using Lines = std::vector<std::string>;

static void test_text() {
	assert(for_screen("Plain text, 100%") == "Plain text, 100%");
	assert(for_screen("Déjà Vu – Beyoncé") == "Deja Vu - Beyonce");
	assert(for_screen("Łódź Žižek Ÿ") == "Lodz Zizek Y");
	assert(for_screen("‘a’ “b” c…") == "'a' \"b\" c...");
	assert(for_screen("日本 🎵") == "?? ?");
	// Nothing in a song's name may move the cursor or clear the screen.
	assert(for_screen("a\x1b[2J\nb\x7f") == "a [2J b?");
	// Cut-off and broken letters must not read past the end.
	for (const char *broken : {"a\xC3", "\xF0\x9F", "\xE2\x80", "\x80\x80", "\xFF"})
		for (char c : for_screen(broken))
			assert(c >= 0x20 && c < 0x7F);
}

static void test_wrap() {
	assert(wrap("", 10, 2).empty());
	assert(wrap("short", 10, 2) == (Lines{"short"}));
	assert(wrap("one two three", 8, 2) == (Lines{"one two", "three"}));
	assert(wrap("exactly10!", 10, 1) == (Lines{"exactly10!"}));
	assert(wrap("abcdefghijkl", 5, 3) == (Lines{"abcde", "fghij", "kl"}));
	assert(wrap("one two three four", 8, 2) == (Lines{"one two", "three..."}));
	for (int width = 4; width < 30; width++)
		for (const std::string &line : wrap("a song with quite a longwindedtitle in it", width, 3))
			assert((int)line.size() <= width);
}

static void test_ring() {
	static Ring ring;
	static uint8_t in[5000], out[5000];
	ring.head = 0xffff0000u; // the counters wrap around during the test
	ring.tail = ring.head;
	uint32_t written = 0, read = 0;
	for (int i = 0; i < 2000; i++) {
		uint32_t n = rand() % sizeof(in);
		if (n <= ring_free(&ring)) {
			for (uint32_t j = 0; j < n; j++) in[j] = (written + j) * 31 >> 3;
			ring_write(&ring, in, n);
			written += n;
		}
		n = rand() % sizeof(out);
		if (n <= ring_used(&ring)) {
			ring_read(&ring, out, n);
			for (uint32_t j = 0; j < n; j++) assert(out[j] == (uint8_t)((read + j) * 31 >> 3));
			read += n;
		}
	}
	assert(written > 4 * RING_SIZE && ring_used(&ring) == written - read);
}

static std::vector<int16_t> convert(const std::vector<int16_t> &in, int frames_at_once) {
	Resampler resampler;
	std::vector<int16_t> out;
	for (size_t at = 0; at < in.size(); at += frames_at_once * 2)
		resampler.run(&in[at], std::min<size_t>(frames_at_once, (in.size() - at) / 2), out);
	return out;
}

static void test_resample() {
	const double turn = 2 * 3.14159265358979;
	std::vector<int16_t> in;
	for (int i = 0; i < 44100; i++) {
		in.push_back(lrint(10000 * sin(turn * 440 * i / 44100)));
		in.push_back(lrint(10000 * sin(turn * 5000 * i / 44100)));
	}
	std::vector<int16_t> out = convert(in, 1024);
	assert(abs((int)out.size() / 2 - 48000) < 20);
	// The same sound however it's cut up, or there would be clicks.
	assert(convert(in, 7) == out);
	// Compare with the exact waves, away from the ends.
	double worst[2] = {};
	for (int i = 100; i < 47900; i++)
		for (int side = 0; side < 2; side++)
			worst[side] = std::max(worst[side], fabs(out[i * 2 + side] - 10000 * sin(turn * (side ? 5000 : 440) * i / 48000)));
	printf("resampler: off by at most %.0f and %.0f in 10000\n", worst[0], worst[1]);
	assert(worst[0] < 20 && worst[1] < 100);
	// The loudest sound must not wrap around to the opposite sign.
	std::vector<int16_t> loud(2000, 32767);
	for (int16_t sample : convert(loud, 100))
		assert(sample > -5000);
}

int main() {
	test_text();
	test_wrap();
	test_ring();
	test_resample();
	puts("ok");
}
