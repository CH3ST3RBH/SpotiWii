#include "cover.h"
#include <csetjmp>
#include <cstdio>
#include <jpeglib.h>

struct Failure {
	jpeg_error_mgr base;
	jmp_buf back;
};

static void give_up(j_common_ptr info) { longjmp(((Failure *)info->err)->back, 1); }
static void say_nothing(j_common_ptr) {}

Cover decode_cover(const Bytes &jpeg, int size) {
	Cover cover;
	Bytes row;
	jpeg_decompress_struct info;
	Failure failure;
	info.err = jpeg_std_error(&failure.base);
	failure.base.error_exit = give_up;
	failure.base.output_message = say_nothing;
	if (setjmp(failure.back)) {
		jpeg_destroy_decompress(&info);
		return Cover();
	}
	jpeg_create_decompress(&info);
	jpeg_mem_src(&info, (unsigned char *)jpeg.data(), jpeg.size());
	jpeg_read_header(&info, TRUE);
	info.out_color_space = JCS_YCbCr; // what the screen uses, so no conversion
	info.scale_denom = 8;
	info.scale_num = 8;
	jpeg_calc_output_dimensions(&info);
	while (info.scale_num > 1 && (int)std::max(info.output_width, info.output_height) > size) {
		info.scale_num--;
		jpeg_calc_output_dimensions(&info);
	}
	if ((int)std::max(info.output_width, info.output_height) > size)
		longjmp(failure.back, 1);
	jpeg_start_decompress(&info);
	cover.width = info.output_width & ~1;
	cover.height = info.output_height;
	cover.pixels.reserve(cover.width / 2 * cover.height);
	row.resize(info.output_width * info.output_components);
	while (info.output_scanline < info.output_height) {
		JSAMPROW rows[1] = {row.data()};
		jpeg_read_scanlines(&info, rows, 1);
		for (int x = 0; x < cover.width; x += 2) {
			const u8 *a = &row[x * 3], *b = a + 3;
			cover.pixels.push_back(a[0] << 24 | (a[1] + b[1]) / 2 << 16 | b[0] << 8 | (a[2] + b[2]) / 2);
		}
	}
	jpeg_finish_decompress(&info);
	jpeg_destroy_decompress(&info);
	return cover;
}

void draw_cover(const Cover &cover, void *framebuffer, int stride, int x, int y) {
	for (int row = 0; row < cover.height; row++) {
		u32 *out = (u32 *)((u8 *)framebuffer + (y + row) * stride) + x / 2;
		for (int i = 0; i < cover.width / 2; i++)
			out[i] = cover.pixels[row * cover.width / 2 + i];
	}
}
