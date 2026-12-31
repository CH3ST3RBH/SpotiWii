// Cover art, ready to copy to the screen.
#pragma once
#include <gccore.h>
#include <vector>
#include "util.h"

struct Cover {
	int width = 0, height = 0;    // width is even
	std::vector<u32> pixels;      // two pixels each, as the Wii's screen wants them
};

// Decodes a JPEG, shrunk to fit in size x size. Empty on failure.
Cover decode_cover(const Bytes &jpeg, int size);
void draw_cover(const Cover &cover, void *framebuffer, int stride, int x, int y);
