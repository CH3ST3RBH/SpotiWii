#include "link.h"
#include <errno.h>
#include <gccore.h>
#include <network.h>
#include <poll.h>
#include <ogc/lwp_watchdog.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "audio.h"

#define MAX_PAYLOAD 8192
#define QUIET_LIMIT_MS 5000

static lwp_t thread = LWP_THREAD_NULL;
static mutex_t lock;
static volatile LinkState state = LINK_NETWORK;
static volatile bool quit, reconnect;
static volatile s32 sock = -1;
static volatile u32 own_address;
static u8 helper[4];
static u16 helper_port;
static SongInfo info;
static u64 info_time;
static u8 payload[MAX_PAYLOAD + 1] ATTRIBUTE_ALIGN(32);

static bool stopping(void) { return quit || reconnect; }

static bool wait_ready(s32 s, u32 events) {
	for (int waited = 0; waited < QUIET_LIMIT_MS && !stopping(); waited += 250) {
		struct pollsd poll = {.socket = s, .events = events};
		s32 ready = net_poll(&poll, 1, 250);
		if (ready < 0)
			return false;
		if (ready > 0)
			return true;
	}
	return false;
}

static bool read_all(s32 s, void *dst, u32 len) {
	u8 *at = dst;
	while (len) {
		if (!wait_ready(s, POLLIN))
			return false;
		s32 got = net_recv(s, at, len, 0);
		if (got <= 0)
			return false;
		at += got;
		len -= got;
	}
	return true;
}

static s32 open_helper(void) {
	s32 s = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s < 0)
		return s;
	struct sockaddr_in to;
	memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET;
	to.sin_port = htons(helper_port);
	LWP_MutexLock(lock);
	memcpy(&to.sin_addr.s_addr, helper, 4);
	LWP_MutexUnlock(lock);

	// Connect without blocking, so a wrong address can still be changed.
	u32 one = 1;
	net_ioctl(s, FIONBIO, &one);
	bool ok = false;
	for (int waited = 0; waited < QUIET_LIMIT_MS && !stopping(); waited += 100) {
		s32 ret = net_connect(s, (struct sockaddr *)&to, sizeof(to));
		if (ret == 0 || ret == -EISCONN) {
			ok = true;
			break;
		}
		if (ret != -EINPROGRESS && ret != -EALREADY && ret != -EAGAIN)
			break;
		usleep(100 * 1000);
	}
	one = 0;
	net_ioctl(s, FIONBIO, &one);
	u8 hello[4];
	if (ok && net_send(s, "SPW1", 4, 0) == 4 && read_all(s, hello, 4) &&
		!memcmp(hello, "SPW1", 4))
		return s;
	net_close(s);
	return -1;
}

static void receive(s32 s) {
	u8 head[8];
	while (!stopping() && read_all(s, head, sizeof(head))) {
		u32 len = (u32)head[4] << 24 | head[5] << 16 | head[6] << 8 | head[7];
		if (len > MAX_PAYLOAD || !read_all(s, payload, len))
			return;
		if (head[0] == 'A') {
			while (ring_free(&g_ring) < len && !stopping())
				usleep(5000);
			if (!stopping())
				ring_write(&g_ring, payload, len);
		} else if (head[0] == 'M') {
			LWP_MutexLock(lock);
			info_parse(&info, (const char *)payload, len);
			info_time = gettime();
			LWP_MutexUnlock(lock);
		}
	}
}

static void *run(void *arg) {
	(void)arg;
	while (!quit) {
		struct in_addr local, mask, gateway;
		state = LINK_NETWORK;
		if (if_configex(&local, &mask, &gateway, true, 5) >= 0) {
			own_address = local.s_addr;
			break;
		}
		state = LINK_NO_NETWORK;
		for (int i = 0; i < 20 && !quit; i++)
			usleep(100 * 1000);
	}
	while (!quit) {
		reconnect = false;
		state = LINK_CONNECTING;
		s32 s = open_helper();
		if (s >= 0) {
			LWP_MutexLock(lock);
			sock = s;
			LWP_MutexUnlock(lock);
			state = LINK_CONNECTED;
			receive(s);
			LWP_MutexLock(lock);
			sock = -1;
			memset(&info, 0, sizeof(info));
			LWP_MutexUnlock(lock);
			net_close(s);
			audio_flush();
		}
		for (int i = 0; i < 10 && !stopping(); i++)
			usleep(100 * 1000);
	}
	return NULL;
}

void link_start(const u8 address[4], u16 port) {
	memcpy(helper, address, 4);
	helper_port = port;
	LWP_MutexInit(&lock, false);
	LWP_CreateThread(&thread, run, NULL, NULL, 32 * 1024, 80);
}

void link_set_address(const u8 address[4]) {
	LWP_MutexLock(lock);
	memcpy(helper, address, 4);
	LWP_MutexUnlock(lock);
	reconnect = true;
}

LinkState link_state(void) { return state; }
u32 link_own_address(void) { return own_address; }

void link_button(char button) {
	LWP_MutexLock(lock);
	if (sock >= 0)
		net_send(sock, &button, 1, 0);
	LWP_MutexUnlock(lock);
}

void link_info(SongInfo *out, u64 *received_at) {
	LWP_MutexLock(lock);
	*out = info;
	*received_at = info_time;
	LWP_MutexUnlock(lock);
}

void link_stop(void) {
	quit = true;
	// While the network is still starting there is nothing to close.
	if (own_address)
		LWP_JoinThread(thread, NULL);
}
