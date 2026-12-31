#include "stream.h"
#include <gccore.h>
#include <mbedtls/aes.h>
#include <tremor/ivorbisfile.h>
#include <algorithm>
#include <cstring>
#include "http.h"
#include "resample.h"
#include "ring.h"

static constexpr size_t CHUNK = 128 * 1024;
static constexpr int CHUNKS_KEPT = 4;
static constexpr u32 BLOCK = 4096;              // sent to the sound chip at a time
static constexpr u32 BYTES_PER_SECOND = 48000 * 4;
static constexpr u32 START_FILL = BYTES_PER_SECOND / 2;

// Fixed starting counter for Spotify's audio files (librespot's AUDIO_AESIV).
static const u8 COUNTER[16] = {0x72, 0xe0, 0x67, 0xfb, 0xdd, 0xcb, 0xcf, 0x77,
	0xeb, 0xe8, 0xbc, 0x64, 0x3f, 0x63, 0x0d, 0x93};

static Ring ring;
static s16 blocks[2][BLOCK / 2] ATTRIBUTE_ALIGN(32);
static int next_block;
static volatile bool sounding, paused, finishing;
static volatile int loudness = 256; // out of 256

// Runs in an interrupt when a block starts playing. Queues the one after it.
static void queue_block() {
	s16 *block = blocks[next_block];
	next_block = !next_block;
	u32 used = ring_used(&ring);
	if (!sounding && (used >= START_FILL || (finishing && used)))
		sounding = true;
	u32 take = sounding && !paused ? std::min(used, BLOCK) : 0;
	if (take)
		ring_read(&ring, block, take);
	else if (!paused)
		sounding = false; // ran dry: wait until there's enough again
	for (u32 i = 0; i < take / 2; i++)
		block[i] = block[i] * loudness >> 8;
	memset((u8 *)block + take, 0, BLOCK - take);
	DCFlushRange(block, BLOCK);
	AUDIO_InitDMA((u32)block, BLOCK);
}

static void empty_ring() {
	u32 level = IRQ_Disable();
	ring.tail = ring.head;
	sounding = false;
	IRQ_Restore(level);
}

static void decrypt(const Bytes &key, size_t offset, Bytes &data) {
	mbedtls_aes_context aes;
	mbedtls_aes_init(&aes);
	mbedtls_aes_setkey_enc(&aes, key.data(), 128);
	u8 counter[16], leftover[16];
	memcpy(counter, COUNTER, 16);
	// offset is always a multiple of 16, because chunks are
	u32 carry = offset / 16;
	for (int i = 15; i >= 0 && carry; i--) {
		carry += counter[i];
		counter[i] = carry;
		carry >>= 8;
	}
	size_t used = 0;
	mbedtls_aes_crypt_ctr(&aes, data.size(), &used, counter, leftover, data.data(), data.data());
	mbedtls_aes_free(&aes);
}

// Gives the Vorbis decoder a plain, seekable view of the encrypted web file.
struct Source {
	RangeReader web;
	const Bytes &key;
	const std::atomic<bool> &stop;
	size_t skip = 0; // Spotify puts its own page before the Vorbis data
	size_t at = 0;
	bool failed = false;
	struct Chunk { size_t index = SIZE_MAX; Bytes data; } kept[CHUNKS_KEPT];
	int next = 0;

	Source(const std::string &url, const Bytes &key, const std::atomic<bool> &stop)
		: web(url), key(key), stop(stop) {}

	size_t size() const { return web.file_size() > skip ? web.file_size() - skip : 0; }

	const Bytes *chunk(size_t index) {
		for (Chunk &c : kept)
			if (c.index == index)
				return &c.data;
		Chunk &c = kept[next];
		next = (next + 1) % CHUNKS_KEPT;
		c.index = SIZE_MAX;
		if (!web.read(index * CHUNK, CHUNK, c.data, &stop)) {
			failed = true;
			return nullptr;
		}
		decrypt(key, index * CHUNK, c.data);
		c.index = index;
		return &c.data;
	}

	bool open() {
		const Bytes *first = chunk(0);
		if (!first)
			return false;
		// The real music starts at the second Ogg page.
		static const u8 page[4] = {'O', 'g', 'g', 'S'};
		if (first->size() < 8 || memcmp(first->data(), page, 4)) {
			log_line("sound: the file didn't decrypt to Ogg");
			return false;
		}
		auto found = std::search(first->begin() + 4, first->end(), page, page + 4);
		if (found != first->end() && (*first)[5] == 0x06)
			skip = found - first->begin();
		return true;
	}
};

static size_t source_read(void *out, size_t size, size_t count, void *user) {
	Source *s = (Source *)user;
	size_t want = std::min(size * count, s->size() - s->at), done = 0;
	while (done < want) {
		size_t place = s->skip + s->at;
		const Bytes *data = s->chunk(place / CHUNK);
		if (!data || place % CHUNK >= data->size())
			break;
		size_t take = std::min(want - done, data->size() - place % CHUNK);
		memcpy((u8 *)out + done, data->data() + place % CHUNK, take);
		done += take;
		s->at += take;
	}
	return done;
}

static int source_seek(void *user, ogg_int64_t offset, int whence) {
	Source *s = (Source *)user;
	ogg_int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? s->at : s->size();
	if (base + offset < 0 || base + offset > (ogg_int64_t)s->size())
		return -1;
	s->at = base + offset;
	return 0;
}

static long source_tell(void *user) { return ((Source *)user)->at; }

void Stream::decode() {
	Source source(url_, key_, stop_);
	OggVorbis_File vorbis;
	ov_callbacks callbacks = {source_read, source_seek, nullptr, source_tell};
	bool ok = source.open() && ov_open_callbacks(&source, &vorbis, nullptr, 0, callbacks) == 0;
	if (ok) {
		vorbis_info *format = ov_info(&vorbis, -1);
		if (format->channels != 2 || format->rate != 44100) {
			log_line("sound: %d channels at %ld Hz isn't supported", format->channels, format->rate);
			ov_clear(&vorbis);
			ok = false;
		}
	}
	if (!ok) {
		if (!stop_ && on_error)
			on_error();
		return;
	}

	static char pcm[4096];
	Resampler resampler;
	std::vector<s16> converted;
	while (!stop_) {
		int target = seek_ms_.exchange(-1);
		if (target >= 0) {
			empty_ring();
			resampler.reset();
			ov_time_seek(&vorbis, target);
			decoded_ms_ = target;
		}
		if (ring_free(&ring) < sizeof(pcm) * 2) {
			sleep_ms(10);
			continue;
		}
		int section;
		long got = ov_read(&vorbis, pcm, sizeof(pcm), &section);
		if (got == OV_HOLE)
			continue;
		if (got <= 0) {
			ok = got == 0 && !source.failed;
			// Let the last few seconds be heard, unless the person skips or seeks.
			finishing = true;
			while (!stop_ && seek_ms_ < 0 && ring_used(&ring))
				sleep_ms(10);
			if (!ok || seek_ms_ < 0)
				break;
			finishing = false;
			continue;
		}
		converted.clear();
		resampler.run((const s16 *)pcm, got / 4, converted);
		ring_write(&ring, converted.data(), converted.size() * 2);
		decoded_ms_ = (int)ov_time_tell(&vorbis);
	}
	ov_clear(&vorbis);

	if (!stop_) {
		if (ok && on_end)
			on_end();
		else if (!ok && on_error)
			on_error();
	}
}

void Stream::init() {
	AUDIO_Init(nullptr);
	AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
	AUDIO_RegisterDMACallback(queue_block);
	queue_block();
	AUDIO_StartDMA();
}

void Stream::shutdown() {
	stop();
	AUDIO_StopDMA();
	AUDIO_RegisterDMACallback(nullptr);
}

void Stream::play(const std::string &url, const Bytes &key, int start_ms) {
	stop();
	url_ = url;
	key_ = key;
	seek_ms_ = start_ms > 0 ? start_ms : -1;
	decoded_ms_ = start_ms;
	finishing = false;
	paused = false;
	thread_ = Thread([this] { decode(); });
}

void Stream::stop() {
	stop_ = true;
	if (thread_.joinable())
		thread_.join();
	stop_ = false;
	empty_ring();
}

void Stream::pause(bool now) { paused = now; }
void Stream::seek(int ms) { seek_ms_ = ms; }

void Stream::set_volume(int percent) {
	percent = std::clamp(percent, 0, 100);
	loudness = percent * percent * 256 / 10000; // sounds even to the ear
}

int Stream::position_ms() const {
	int waiting = (u64)ring_used(&ring) * 1000 / BYTES_PER_SECOND;
	return std::max(0, decoded_ms_ - waiting);
}
