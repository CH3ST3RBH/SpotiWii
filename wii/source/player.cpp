#include "player.h"
#include <gccore.h>
#include <network.h>
#include <algorithm>
#include <ctime>
#include "http.h"
#include "signin.h"

using namespace Connect;

static constexpr int COVER_SIZE = 200;
// Certificates can't be checked if the clock is years out.
static constexpr time_t OLDEST_DATE = 1798675200; // 31 December 2026

void Player::start() {
	stream_.init();
	stream_.on_end = [this] { post([this] {
		have_song_ = false;
		if (!spirc_)
			return;
		if (spirc_->repeat_track())
			spirc_->replay_current();
		else if (spirc_->at_last_track())
			spirc_->notify_track_end(volume_);
		else
			spirc_->skip(true);
	}); };
	stream_.on_error = [this] { post([this] { fail_song("This song's sound couldn't be loaded."); }); };
	thread_ = Thread([this] { run(); });
}

void Player::shutdown() {
	quit_ = true;
	thread_.join();
	stream_.shutdown();
}

void Player::press(Button button) { post([this, button] { on_button(button); }); }

View Player::view() {
	std::lock_guard<std::mutex> hold(view_mutex_);
	View copy = view_;
	copy.position_ms = have_song_ ? stream_.position_ms() : start_ms_;
	return copy;
}

void Player::post(std::function<void()> work) {
	std::lock_guard<std::mutex> hold(queue_mutex_);
	queue_.push_back(std::move(work));
}

bool Player::run_queue() {
	std::function<void()> work;
	{
		std::lock_guard<std::mutex> hold(queue_mutex_);
		if (queue_.empty())
			return false;
		work = std::move(queue_.front());
		queue_.pop_front();
	}
	work();
	return true;
}

void Player::say(const std::string &message) {
	log_line("player: %s", message.c_str());
	std::lock_guard<std::mutex> hold(view_mutex_);
	view_.message = message;
}

bool Player::sleep_unless_quitting(int ms) {
	for (; ms > 0 && !quit_; ms -= 100)
		sleep_ms(100);
	return !quit_;
}

void Player::run() {
	int failures = 0;
	if (join_network()) {
		device_id_ = device_id();
		while (!quit_) {
			if (!connected_) {
				if (connect()) {
					failures = 0;
				} else {
					failures = std::min(failures + 1, 5);
					sleep_unless_quitting(2000 << failures);
				}
				continue;
			}
			if (!run_queue())
				sleep_ms(20);
			tick();
		}
	}
	stream_.stop();
	if (spirc_) {
		if (connected_)
			spirc_->goodbye();
		spirc_->stop();
	}
	if (ap_)
		ap_->disconnect();
	spirc_.reset();
	ap_.reset();
}

bool Player::join_network() {
	say("Joining your network...");
	while (!quit_) {
		if (time(nullptr) < OLDEST_DATE) {
			say("The Wii's date is wrong. Set it in Wii Options > Wii Settings > Calendar.");
			return false;
		}
		// Also needed for the ordinary socket functions, which net_init() doesn't set up.
		in_addr address, mask, gateway;
		if (if_configex(&address, &mask, &gateway, true, 3) >= 0) {
			http_init();
			return true;
		}
		say("No network. Check the Internet settings in the Wii Menu.");
		sleep_unless_quitting(3000);
	}
	return false;
}

bool Player::sign_in(Credentials &credentials) {
	std::string token, error;
	bool ok = sign_in_with_code([this](const std::string &address, const std::string &code) {
		std::lock_guard<std::mutex> hold(view_mutex_);
		view_.screen = View::SIGN_IN;
		view_.message.clear();
		view_.address = address;
		view_.code = code;
	}, [this] { return !quit_; }, token, error);
	{
		std::lock_guard<std::mutex> hold(view_mutex_);
		view_.screen = View::STARTING;
		view_.code.clear();
	}
	if (!ok) {
		if (!error.empty())
			say(error + " Trying again...");
		return false;
	}
	credentials.auth_type = 3;
	credentials.auth_data.assign(token.begin(), token.end());
	return true;
}

static const char *refusal_text(int code) {
	switch (code) {
	case 9: return "Spotify says this account can't be used in this country.";
	case 11: return "Spotify Premium is needed to play on the Wii.";
	case 15: return "Spotify wants an extra check. Sign in at spotify.com, then try again.";
	default: return "Spotify turned the sign-in down.";
	}
}

bool Player::connect() {
	say(spirc_ ? "The connection dropped. Reconnecting..." : "Connecting to Spotify...");
	// The card might be missing, so the copy in memory comes first.
	bool saved = !saved_.auth_data.empty() || load_sign_in(saved_);
	Credentials credentials = saved_;
	if (!saved && !sign_in(credentials))
		return false;
	credentials.device_id = device_id_;
	say("Connecting to Spotify...");

	auto ap = std::make_unique<AP>();
	AP *raw = ap.get();
	AP::Callbacks from_ap;
	from_ap.on_packet = [this](uint8_t cmd, std::vector<uint8_t> payload) {
		post([this, cmd, payload = std::move(payload)] { on_packet(cmd, payload); });
	};
	from_ap.on_disconnect = [this, raw] { post([this, raw] {
		if (ap_.get() == raw)
			connected_ = false;
	}); };
	if (!ap->connect(credentials, from_ap)) {
		int code = ap->refusal();
		if (code < 0) {
			say("Couldn't connect to Spotify. Trying again...");
		} else {
			// 12: the sign-in is no longer good. Ask for a new one.
			if (saved && code == 12) {
				saved_ = {};
				forget_sign_in();
			}
			say(refusal_text(code));
		}
		return false;
	}
	if (!ap->reusable_creds().empty()) {
		saved_.username = ap->canonical_username();
		saved_.auth_type = ap->reusable_type();
		saved_.auth_data = ap->reusable_creds();
		if (!save_sign_in(saved_))
			log_line("player: couldn't save the sign-in to the SD card");
	}

	std::unique_ptr<AP> old = std::move(ap_);
	ap_ = std::move(ap);
	connected_ = true;
	if (spirc_) {
		spirc_->use_connection(ap_.get());
	} else {
		spirc_ = std::make_unique<Spirc>(ap_.get(), ap_->canonical_username(), "Wii", device_id_);
		spirc_->start(callbacks());
	}
	say("");
	std::lock_guard<std::mutex> hold(view_mutex_);
	view_.screen = View::READY;
	return true;
}

Spirc::Callbacks Player::callbacks() {
	Spirc::Callbacks c;
	c.on_play = [this](const std::string &, int position) { post([this, position] {
		// A new song is coming; its details and sound follow.
		request_++;
		stream_.stop();
		have_song_ = false;
		start_ms_ = position;
		say("Loading...");
	}); };
	c.on_file_ready = [this](const std::vector<uint8_t> &file, const std::vector<uint8_t> &song, int position) {
		post([this, file, song, position] { on_song(file, song, position); });
	};
	c.on_playing_changed = [this](bool playing, int) { post([this, playing] {
		playing_ = playing;
		stream_.pause(!playing);
		std::lock_guard<std::mutex> hold(view_mutex_);
		view_.playing = playing;
	}); };
	c.on_seek = [this](int position) { post([this, position] {
		start_ms_ = position;
		if (have_song_)
			stream_.seek(position);
	}); };
	c.on_volume = [this](int percent) { post([this, percent] { set_volume(percent); }); };
	c.on_track_changed = [this](const std::string &title, const std::string &artist, const std::string &cover,
			int64_t duration, bool, const std::string &, const std::string &) {
		post([this, title, artist, cover, duration] {
			{
				std::lock_guard<std::mutex> hold(view_mutex_);
				view_.title = title;
				view_.artist = artist;
				view_.duration_ms = duration;
			}
			load_cover(cover);
		});
	};
	c.on_became_inactive = [this] { post([this] {
		request_++;
		stream_.stop();
		have_song_ = playing_ = false;
		start_ms_ = 0;
		say("");
		std::lock_guard<std::mutex> hold(view_mutex_);
		view_.playing = false;
		view_.title.clear();
		view_.artist.clear();
		view_.duration_ms = 0;
		view_.cover.reset();
		cover_url_.clear();
	}); };
	return c;
}

void Player::on_song(const Bytes &file, const Bytes &song, int start_ms) {
	if (file.empty()) {
		fail_song("Spotify has no version of this that the Wii can play.");
		return;
	}
	uint32_t request = ++request_;
	start_ms_ = start_ms;
	spirc_->resolve_cdn(file, [this, request, file, song](bool ok, std::string url) {
		post([this, request, file, song, ok, url] {
			if (request != request_)
				return;
			if (!ok) {
				fail_song("Couldn't find this song's sound.");
				return;
			}
			url_ = url;
			// Ask for the key: file, song, our number for the request, two zeroes.
			Bytes ask(file);
			ask.insert(ask.end(), song.begin(), song.end());
			for (int shift = 24; shift >= 0; shift -= 8)
				ask.push_back(request >> shift);
			ask.push_back(0);
			ask.push_back(0);
			if (!ap_->send_packet(Cmd::RequestKey, ask))
				fail_song("Couldn't ask Spotify for this song.");
		});
	});
}

void Player::on_packet(uint8_t cmd, const Bytes &payload) {
	if (cmd != Cmd::AesKey && cmd != Cmd::AesKeyError) {
		if (spirc_)
			spirc_->on_packet(cmd, payload);
		return;
	}
	if (payload.size() < 4)
		return;
	uint32_t request = (uint32_t)payload[0] << 24 | payload[1] << 16 | payload[2] << 8 | payload[3];
	if (request != request_)
		return;
	if (cmd == Cmd::AesKeyError || payload.size() < 20) {
		// Stop here. Skipping on would only make Spotify refuse song after song.
		fail_song("Spotify wouldn't let the Wii play this song. It blocks unofficial players on some accounts.");
		return;
	}
	stream_.play(url_, Bytes(payload.begin() + 4, payload.begin() + 20), start_ms_);
	stream_.pause(!playing_);
	have_song_ = true;
	say("");
}

void Player::fail_song(const std::string &why) {
	stream_.stop();
	have_song_ = false;
	say(why);
	if (spirc_)
		spirc_->notify(false, start_ms_, volume_);
}

void Player::set_volume(int percent) {
	volume_ = std::clamp(percent, 0, 100);
	stream_.set_volume(volume_);
	std::lock_guard<std::mutex> hold(view_mutex_);
	view_.volume = volume_;
}

void Player::on_button(Button button) {
	if (!spirc_)
		return;
	int position = have_song_ ? stream_.position_ms() : start_ms_;
	switch (button) {
	case PLAY_PAUSE:
		if (have_song_)
			spirc_->notify(!playing_, position, volume_);
		break;
	case NEXT:
		if (!spirc_->at_last_track())
			spirc_->skip(true);
		break;
	case PREVIOUS:
		if (have_song_ && position > 3000)
			spirc_->seek_to(0);
		else
			spirc_->skip(false);
		break;
	case LOUDER:
	case QUIETER:
		set_volume(volume_ + (button == LOUDER ? 5 : -5));
		spirc_->notify(playing_, position, volume_);
		break;
	}
}

void Player::load_cover(const std::string &url) {
	if (url == cover_url_)
		return;
	cover_url_ = url;
	{
		std::lock_guard<std::mutex> hold(view_mutex_);
		view_.cover.reset();
	}
	if (url.empty())
		return;
	Thread::run_detached([this, url] {
		Bytes jpeg;
		if (http_fetch(url, nullptr, jpeg) != 200)
			return;
		auto cover = std::make_shared<const Cover>(decode_cover(jpeg, COVER_SIZE));
		post([this, url, cover] {
			std::lock_guard<std::mutex> hold(view_mutex_);
			if (url == cover_url_)
				view_.cover = cover;
		});
	});
}

// Once a second, keep Spotify's idea of the position right.
void Player::tick() {
	if (now_ms() - last_tick_ < 1000)
		return;
	last_tick_ = now_ms();
	if (spirc_ && playing_ && have_song_)
		spirc_->notify(true, stream_.position_ms(), volume_);
}
