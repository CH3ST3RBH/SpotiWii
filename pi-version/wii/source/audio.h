#pragma once
#include <gctypes.h>
#include "ring.h"

extern Ring g_ring;

void audio_init(void);
void audio_stop(void);
// Call once per video frame: keeps the Wii in step with the helper's clock.
void audio_tune(void);
// Forget buffered sound. Only call while the network thread isn't writing.
void audio_flush(void);
bool audio_playing(void);
