// Ties sign-in, the connection to Spotify and the sound together.
//
// Everything happens on the player's own thread. Other threads, including the
// ones Spotify's messages arrive on, only add work to its queue.
#pragma once
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include "connect/ap.h"
#include "connect/spirc.h"
#include "cover.h"
#include "stream.h"
#include "thread.h"

// What the screen shows.
struct View {
	enum Screen { STARTING, SIGN_IN, READY } screen = STARTING;
	std::string message;           // what it's doing, or what went wrong
	std::string address, code;     // for SIGN_IN
	std::string title, artist;
	int position_ms = 0, duration_ms = 0;
	int volume = 100;
	bool playing = false;
	std::shared_ptr<const Cover> cover;
};

class Player {
public:
	enum Button { PLAY_PAUSE, NEXT, PREVIOUS, LOUDER, QUIETER };

	void start();
	// Tells Spotify the Wii is leaving, and stops everything.
	void shutdown();
	void press(Button button);
	View view();

private:
	void post(std::function<void()> work);
	void run();
	bool run_queue();
	void say(const std::string &message);
	bool sleep_unless_quitting(int ms);

	bool join_network();
	bool sign_in(Credentials &credentials);
	bool connect();
	Connect::Spirc::Callbacks callbacks();
	void on_packet(uint8_t cmd, const Bytes &payload);
	void on_button(Button button);
	void on_song(const Bytes &file, const Bytes &song, int start_ms);
	void fail_song(const std::string &why);
	void set_volume(int percent);
	void load_cover(const std::string &url);
	void tick();

	Thread thread_;
	std::atomic<bool> quit_{false};
	std::mutex queue_mutex_;
	std::deque<std::function<void()>> queue_;
	std::mutex view_mutex_;
	View view_;

	std::unique_ptr<Connect::AP> ap_;
	std::unique_ptr<Connect::Spirc> spirc_;
	Stream stream_;
	std::string device_id_;
	Credentials saved_;         // from the last sign-in; empty before that
	bool connected_ = false;
	bool playing_ = false;
	bool have_song_ = false;    // the current song's sound has started
	int volume_ = 100;
	uint32_t request_ = 0;      // goes up with every song, to spot late answers
	std::string url_;
	int start_ms_ = 0;
	std::string cover_url_;
	uint32_t last_tick_ = 0;
};
