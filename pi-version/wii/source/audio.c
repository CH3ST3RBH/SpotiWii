#include "audio.h"
#include <aesndlib.h>
#include <gccore.h>

#define RATE 48000.0f
#define BLOCK 4096u              // 21 ms per block
#define TARGET_FILL (192u * 400) // start once 400 ms is waiting
#define MAX_TUNE 0.004f          // at most 0.4% faster or slower

Ring g_ring;

static u8 blocks[3][BLOCK] ATTRIBUTE_ALIGN(32);
static int next_block;
static volatile bool playing;
static AESNDPB *voice;
static float smooth_fill;

// Runs in an interrupt each time the sound chip needs another block.
static void fill_voice(AESNDPB *pb, u32 state) {
	if (state != VOICE_STATE_STREAM)
		return;
	u8 *block = blocks[next_block];
	next_block = (next_block + 1) % 3;
	u32 used = ring_used(&g_ring);
	if (!playing && used >= TARGET_FILL)
		playing = true;
	else if (playing && used < BLOCK)
		playing = false; // ran dry: wait for a full buffer again
	if (playing)
		ring_read(&g_ring, block, BLOCK);
	else
		memset(block, 0, BLOCK);
	DCFlushRange(block, BLOCK);
	AESND_SetVoiceBuffer(pb, block, BLOCK);
}

void audio_init(void) {
	AESND_Init();
	DCFlushRange(blocks, sizeof(blocks));
	voice = AESND_AllocateVoice(fill_voice);
	AESND_SetVoiceFormat(voice, VOICE_STEREO16);
	AESND_SetVoiceFrequency(voice, RATE);
	AESND_SetVoiceVolume(voice, 255, 255);
	AESND_SetVoiceStream(voice, true);
	AESND_SetVoiceBuffer(voice, blocks[0], BLOCK);
	next_block = 1;
	AESND_SetVoiceStop(voice, false);
	AESND_Pause(false);
}

void audio_stop(void) {
	AESND_SetVoiceStop(voice, true);
	AESND_Pause(true);
	AESND_Reset();
}

void audio_flush(void) {
	u32 level = IRQ_Disable();
	g_ring.tail = g_ring.head;
	playing = false;
	IRQ_Restore(level);
}

bool audio_playing(void) { return playing; }

void audio_tune(void) {
	if (!playing) {
		smooth_fill = TARGET_FILL;
		return;
	}
	smooth_fill += (ring_used(&g_ring) - smooth_fill) * 0.01f;
	float change = (smooth_fill - TARGET_FILL) / TARGET_FILL * 0.01f;
	if (change > MAX_TUNE) change = MAX_TUNE;
	if (change < -MAX_TUNE) change = -MAX_TUNE;
	AESND_SetVoiceFrequency(voice, RATE * (1.0f + change));
}
