// The parts of the Wii app that don't need a Wii.
// Run with: cc -Wall -Wextra -o /tmp/t tests/test_wii_code.c wii/source/info.c && /tmp/t
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../wii/source/info.h"
#include "../wii/source/ring.h"

int main(void) {
	static Ring ring;
	static uint8_t in[5000], out[5000];
	ring.head = ring.tail = 0xffff0000u; // counters wrap around during the test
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

	SongInfo info;
	const char full[] = "Song\nBand\nAlbum\nplaying\n1500\n240000\n40";
	info_parse(&info, full, sizeof(full) - 1);
	assert(!strcmp(info.title, "Song") && !strcmp(info.album, "Album"));
	assert(!strcmp(info.status, "playing") && info.position_ms == 1500);
	assert(info.duration_ms == 240000 && info.volume == 40);

	info_parse(&info, "Only\x1b[2J title", 14);
	assert(!strcmp(info.title, "Only[2J title") && info.volume == -1);

	char longest[500];
	memset(longest, 'x', sizeof(longest));
	info_parse(&info, longest, sizeof(longest));
	assert(strlen(info.title) == 120 && !info.artist[0]);
	puts("ok");
	return 0;
}
