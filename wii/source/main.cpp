// Spwiitify: a Spotify speaker for the Wii.
#include <fat.h>
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <algorithm>
#include <cstdio>
#include "player.h"
#include "text.h"

static constexpr int COVER_X = 410, COVER_Y = 90;
static constexpr int COLUMNS = 45; // the text area, left of the cover

static void *framebuffer;
static int stride;
static volatile bool power_off;

static void on_power(void) { power_off = true; }
static void on_remote_power(s32) { power_off = true; }

static void video_start() {
	VIDEO_Init();
	GXRModeObj *mode = VIDEO_GetPreferredMode(nullptr);
	framebuffer = MEM_K0_TO_K1(SYS_AllocateFramebuffer(mode));
	stride = mode->fbWidth * VI_DISPLAY_PIX_SZ;
	VIDEO_ClearFrameBuffer(mode, framebuffer, COLOR_BLACK);
	console_init(framebuffer, 30, 40, (COLUMNS + 2) * 8, mode->xfbHeight - 80, stride);
	VIDEO_Configure(mode);
	VIDEO_SetNextFramebuffer(framebuffer);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (mode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();
}

// Writes text at a row, over as many rows as given, and blanks the rest.
static void put(int row, const std::string &text, int rows = 1) {
	std::vector<std::string> lines = wrap(for_screen(text), COLUMNS - 1, rows);
	for (int i = 0; i < rows; i++)
		printf("\x1b[%d;0H%-*s", row + i, COLUMNS - 1, i < (int)lines.size() ? lines[i].c_str() : "");
}

static void clear_cover() {
	for (int y = COVER_Y; y < COVER_Y + 200; y++) {
		u32 *row = (u32 *)((u8 *)framebuffer + y * stride) + COVER_X / 2;
		std::fill(row, row + 100, (u32)COLOR_BLACK);
	}
}

static void draw(const View &view) {
	put(1, "Spwiitify");
	if (view.screen == View::SIGN_IN) {
		put(4, "To sign in, open this on a phone or computer:", 2);
		put(7, view.address, 2);
		put(9, "and enter this code:");
		put(11, view.code);
		put(13, "It stays signed in, using a file on the SD card.", 2);
		put(20, "HOME: exit");
		return;
	}
	if (view.screen == View::STARTING) {
		put(4, view.message, 3);
		put(20, "HOME: exit");
		return;
	}
	if (view.title.empty()) {
		put(4, "Pick a song in the Spotify app, then choose Wii as the device.", 2);
		put(6, "", 1);
	} else {
		put(4, view.title, 2);
		put(6, view.artist);
	}
	if (view.duration_ms > 0) {
		int position = std::min(view.position_ms, view.duration_ms), filled = position / (view.duration_ms / 28 + 1);
		char line[64];
		snprintf(line, sizeof(line), "%d:%02d [%s%s] %d:%02d", position / 60000, position / 1000 % 60,
			std::string(filled, '=').c_str(), std::string(28 - filled, '-').c_str(),
			view.duration_ms / 60000, view.duration_ms / 1000 % 60);
		put(8, line);
	} else {
		put(8, "");
	}
	put(10, "Volume " + std::to_string(view.volume) + "%" + (view.title.empty() ? "" : view.playing ? "   Playing" : "   Paused"));
	put(12, view.message, 3);
	put(15, "Music from Spotify. This is an unofficial app, not made or approved by Spotify.", 2);
	put(18, "A: play/pause   Left/Right: skip");
	put(19, "+/-: volume     HOME: exit");
}

int main() {
	static Player player;
	video_start();

	WPAD_Init();
	SYS_SetPowerCallback(on_power);
	WPAD_SetPowerButtonCallback(on_remote_power);
	fatInitDefault();
	log_open_file("sd:/apps/spwiitify/log.txt");
	player.start();

	int screen = -1;
	std::shared_ptr<const Cover> cover;
	for (int frame = 0; SYS_MainLoop() && !power_off; frame++) {
		WPAD_ScanPads();
		u32 down = WPAD_ButtonsDown(0);
		if (down & WPAD_BUTTON_HOME) break;
		if (down & WPAD_BUTTON_A) player.press(Player::PLAY_PAUSE);
		if (down & WPAD_BUTTON_RIGHT) player.press(Player::NEXT);
		if (down & WPAD_BUTTON_LEFT) player.press(Player::PREVIOUS);
		if (down & WPAD_BUTTON_PLUS) player.press(Player::LOUDER);
		if (down & WPAD_BUTTON_MINUS) player.press(Player::QUIETER);
#ifdef SPWIITIFY_TEST
		if (frame == 60 * 8) player.press(Player::QUIETER);
		if (frame == 60 * 28) break;
#endif
		if (frame % 6 == 0) {
			View view = player.view();
			if (view.screen != screen) {
				printf("\x1b[2J");
				screen = view.screen;
			}
			draw(view);
			if (view.cover != cover) {
				cover = view.cover;
				clear_cover();
				if (cover)
					draw_cover(*cover, framebuffer, stride, COVER_X, COVER_Y);
			}
			fflush(stdout);
		}
		VIDEO_WaitVSync();
	}

	printf("\x1b[2J\x1b[4;0HClosing...");
	fflush(stdout);
	player.shutdown();
	log_line("Closed.");
	if (power_off)
		SYS_ResetSystem(SYS_POWEROFF, 0, 0);
	return 0;
}
