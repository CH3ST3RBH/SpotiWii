#include "info.h"
#include <stdlib.h>
#include <string.h>

static const char *take_line(const char *at, const char *end, char *out, size_t size) {
	size_t used = 0;
	while (at < end && *at != '\n') {
		// Anything unprintable could move the text cursor, so leave it out.
		if (used + 1 < size && *at >= ' ' && *at <= '~')
			out[used++] = *at;
		at++;
	}
	out[used] = 0;
	return at < end ? at + 1 : end;
}

void info_parse(SongInfo *info, const char *payload, uint32_t len) {
	const char *at = payload, *end = payload + len;
	char number[16];
	memset(info, 0, sizeof(*info));
	at = take_line(at, end, info->title, sizeof(info->title));
	at = take_line(at, end, info->artist, sizeof(info->artist));
	at = take_line(at, end, info->album, sizeof(info->album));
	at = take_line(at, end, info->status, sizeof(info->status));
	at = take_line(at, end, number, sizeof(number));
	info->position_ms = atoi(number);
	at = take_line(at, end, number, sizeof(number));
	info->duration_ms = atoi(number);
	take_line(at, end, number, sizeof(number));
	info->volume = number[0] ? atoi(number) : -1;
}
