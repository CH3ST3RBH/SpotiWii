// Song details, as sent by the helper in an 'M' message.
#pragma once
#include <stdint.h>

typedef struct {
	char title[121], artist[121], album[121], status[16];
	int position_ms, duration_ms, volume;
} SongInfo;

// Reads the seven lines of an 'M' payload. Missing lines become empty or 0.
void info_parse(SongInfo *info, const char *payload, uint32_t len);
