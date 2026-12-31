// Spwiitify: plays Spotify through the Wii, with help from another computer.
#include <fat.h>
#include <gccore.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <wiiuse/wpad.h>
#include "audio.h"
#include "link.h"

#define CONFIG_DIR "sd:/apps/spwiitify"
#define CONFIG_FILE CONFIG_DIR "/helper.txt"
#define PORT 8732

static void *framebuffer;
static volatile bool power_off;

static void on_power(void) { power_off = true; }
static void on_remote_power(s32 channel) { (void)channel; power_off = true; }

static void video_start(void) {
	VIDEO_Init();
	GXRModeObj *mode = VIDEO_GetPreferredMode(NULL);
	framebuffer = MEM_K0_TO_K1(SYS_AllocateFramebuffer(mode));
	console_init(framebuffer, 20, 20, mode->fbWidth - 20, mode->xfbHeight - 20,
		mode->fbWidth * VI_DISPLAY_PIX_SZ);
	VIDEO_Configure(mode);
	VIDEO_SetNextFramebuffer(framebuffer);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (mode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();
}

static bool load_address(u8 address[4]) {
	unsigned a, b, c, d;
	FILE *file = fopen(CONFIG_FILE, "r");
	if (!file)
		return false;
	bool ok = fscanf(file, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 &&
		a < 256 && b < 256 && c < 256 && d < 256;
	fclose(file);
	if (ok) {
		address[0] = a; address[1] = b; address[2] = c; address[3] = d;
	}
	return ok;
}

static bool save_address(const u8 address[4]) {
	mkdir("sd:/apps", 0777);
	mkdir(CONFIG_DIR, 0777);
	FILE *file = fopen(CONFIG_FILE, "w");
	if (!file)
		return false;
	bool ok = fprintf(file, "%u.%u.%u.%u\n", address[0], address[1], address[2], address[3]) > 0;
	return fclose(file) == 0 && ok;
}

// Prints one line of the screen and clears the rest of it.
#define LINE(row, ...) (printf("\x1b[%d;2H", row), printf(__VA_ARGS__), printf("\x1b[K"))

static void draw_player(const SongInfo *song, u64 received_at) {
	int position = song->position_ms;
	if (!strcmp(song->status, "playing"))
		position += ticks_to_millisecs(gettime() - received_at);
	if (song->duration_ms && position > song->duration_ms)
		position = song->duration_ms;

	LINE(6, "%.70s", song->title[0] ? song->title : "Pick a song in the Spotify app");
	LINE(7, "%.70s", song->artist);
	LINE(8, "%.70s", song->album);
	if (song->duration_ms) {
		char bar[41];
		int filled = (s64)position * 40 / song->duration_ms;
		for (int i = 0; i < 40; i++)
			bar[i] = i < filled ? '=' : '-';
		bar[40] = 0;
		LINE(10, "%d:%02d [%s] %d:%02d", position / 60000, position / 1000 % 60, bar,
			song->duration_ms / 60000, song->duration_ms / 1000 % 60);
	} else {
		LINE(10, "%s", "");
	}
	if (song->volume >= 0)
		LINE(12, "Volume %d%%   %s", song->volume, song->status);
	else
		LINE(12, "%s", song->status);
	LINE(13, "%s", audio_playing() ? "" : "Buffering sound...");
	LINE(14, "Playing from Spotify. Unofficial app, not made by Spotify.");
	LINE(16, "A: play/pause   Left/Right: previous/next   +/-: volume");
	LINE(17, "1: change helper address   HOME: exit");
}

static void draw_address(const u8 address[4], int part) {
	LINE(6, "What is the helper computer's address?");
	LINE(7, "On a Raspberry Pi, the command 'hostname -I' shows it.");
	printf("\x1b[10;2H");
	for (int i = 0; i < 4; i++)
		printf(i == part ? "[%3u]%s" : " %3u %s", address[i], i < 3 ? "." : "");
	printf("\x1b[K");
	LINE(12, "Left/Right: choose a number   Up/Down: change it");
	LINE(13, "+/-: change by 10");
	LINE(16, "A: connect   HOME: exit");
}

int main(void) {
	u8 address[4] = {192, 168, 1, 100};
	video_start();
	WPAD_Init();
	SYS_SetPowerCallback(on_power);
	WPAD_SetPowerButtonCallback(on_remote_power);
	fatInitDefault();
	bool known = load_address(address);
	bool editing = !known, guessed = known, save_failed = false;
	int part = 3, shown = -1;

	audio_init();
	link_start(address, PORT);

	while (SYS_MainLoop() && !power_off) {
		WPAD_ScanPads();
		u32 down = WPAD_ButtonsDown(0);
		if (down & WPAD_BUTTON_HOME)
			break;

		// Start from the Wii's own network, so usually only the last number changes.
		u32 own = link_own_address();
		if (!guessed && own) {
			memcpy(address, &own, 3);
			guessed = true;
		}

		LinkState state = link_state();
		int screen = editing ? 100 : (int)state;
		if (screen != shown) {
			printf("\x1b[2J");
			shown = screen;
		}
		LINE(2, "Spwiitify");
		if (save_failed)
			LINE(20, "Couldn't save the address to the SD card.");

		if (editing) {
			if (down & WPAD_BUTTON_LEFT) part = (part + 3) % 4;
			if (down & WPAD_BUTTON_RIGHT) part = (part + 1) % 4;
			if (down & WPAD_BUTTON_UP) address[part]++;
			if (down & WPAD_BUTTON_DOWN) address[part]--;
			if (down & WPAD_BUTTON_PLUS) address[part] += 10;
			if (down & WPAD_BUTTON_MINUS) address[part] -= 10;
			if (down) guessed = true;
			if (down & WPAD_BUTTON_A) {
				save_failed = !save_address(address);
				link_set_address(address);
				editing = false;
			}
			draw_address(address, part);
		} else {
			if (down & WPAD_BUTTON_1)
				editing = true;
			if (state == LINK_CONNECTED) {
				if (down & WPAD_BUTTON_A) link_button('p');
				if (down & WPAD_BUTTON_LEFT) link_button('b');
				if (down & WPAD_BUTTON_RIGHT) link_button('n');
				if (down & WPAD_BUTTON_PLUS) link_button('+');
				if (down & WPAD_BUTTON_MINUS) link_button('-');
				SongInfo song;
				u64 received_at;
				link_info(&song, &received_at);
				draw_player(&song, received_at);
			} else {
				if (state == LINK_NETWORK)
					LINE(6, "Joining your network...");
				else if (state == LINK_NO_NETWORK)
					LINE(6, "No network. Check the Internet settings in the Wii Menu.");
				else
					LINE(6, "Looking for the helper at %u.%u.%u.%u...",
						address[0], address[1], address[2], address[3]);
				LINE(16, "1: change helper address   HOME: exit");
			}
		}
		audio_tune();
		VIDEO_WaitVSync();
	}

	link_stop();
	audio_stop();
	if (power_off)
		SYS_ResetSystem(SYS_POWEROFF, 0, 0);
	return 0;
}
