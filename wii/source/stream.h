// Plays one encrypted Ogg Vorbis file from the web through the Wii's sound.
// Sound is only ever held in memory; nothing is saved to the SD card.
//
// Based on spotify-wiiu's audio.cpp, (c) 2026 Nico Christmann, MIT License.
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include "thread.h"
#include "util.h"

class Stream {
public:
	void init();
	void shutdown();

	// Stops the current file and starts this one. key is 16 bytes.
	void play(const std::string &url, const Bytes &key, int start_ms);
	void pause(bool paused);
	void seek(int ms);
	void stop();
	void set_volume(int percent);

	// The part of the song being heard now, in ms.
	int position_ms() const;

	// Called from the decoding thread, never after stop() was asked for.
	std::function<void()> on_end;
	std::function<void()> on_error;

private:
	void decode();

	std::string url_;
	Bytes key_;
	Thread thread_;
	std::atomic<bool> stop_{false};
	std::atomic<int> seek_ms_{-1};
	std::atomic<int> decoded_ms_{0};
};
