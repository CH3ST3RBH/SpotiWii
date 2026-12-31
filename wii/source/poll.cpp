// Every poll() in the app and in curl comes here first (see --wrap in the Makefile).
//
// If the Wii's own poll() fails, waiting a moment and then trying the socket
// works just as well, because all of the app's sockets are non-blocking.
#include <poll.h>
#include <atomic>
#include <cerrno>
#include "util.h"

extern "C" int __real_poll(struct pollfd *sockets, nfds_t count, int32_t wait);

extern "C" int __wrap_poll(struct pollfd *sockets, nfds_t count, int32_t wait) {
	int ready = __real_poll(sockets, count, wait);
	if (ready >= 0 || count == 0)
		return ready;
	static std::atomic<int> failures{0};
	if (failures++ < 3)
		log_line("poll: failed (%d), so trying without it", errno);
	sleep_ms(10);
	for (nfds_t i = 0; i < count; i++)
		sockets[i].revents = sockets[i].events;
	return count;
}
