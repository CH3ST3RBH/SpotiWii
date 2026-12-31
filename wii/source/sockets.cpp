// Every poll(), send() and recv() in the app and in curl comes here first (see
// --wrap in the Makefile), because the Wii's own versions behave differently.
#include <poll.h>
#include <sys/socket.h>
#include <atomic>
#include <cerrno>
#include "util.h"

extern "C" int __real_poll(struct pollfd *sockets, nfds_t count, int32_t wait);
extern "C" ssize_t __real_send(int socket, const void *data, size_t size, int options);
extern "C" ssize_t __real_recv(int socket, void *data, size_t size, int options);

// The only options the Wii knows: urgent data, peeking and not waiting. It
// refuses to send anything when given another, such as the MSG_NOSIGNAL that curl
// always adds. (The Wii has no such signal, so nothing is lost without it.)
constexpr int WII_OPTIONS = 1 | 2 | 4;

// The emulator ignores unknown options, so the test app refuses them like a Wii.
static bool refused(int options) {
#ifdef SPWIITIFY_TEST
	if (options & ~WII_OPTIONS) {
		errno = EOPNOTSUPP;
		return true;
	}
#endif
	(void)options;
	return false;
}

static ssize_t checked(const char *what, ssize_t result, size_t size) {
	static std::atomic<int> failures{0};
	int error = errno;
	if (result < 0 && error != EAGAIN && error != EWOULDBLOCK && failures++ < 10)
		log_line("network: %s of %u bytes failed (%d)", what, (unsigned)size, error);
	errno = error;
	return result;
}

extern "C" ssize_t __wrap_send(int socket, const void *data, size_t size, int options) {
	options &= WII_OPTIONS;
	return checked("send", refused(options) ? -1 : __real_send(socket, data, size, options), size);
}

extern "C" ssize_t __wrap_recv(int socket, void *data, size_t size, int options) {
	options &= WII_OPTIONS;
	return checked("receive", refused(options) ? -1 : __real_recv(socket, data, size, options), size);
}

// If the Wii's own poll() fails, waiting a moment and then trying the socket
// works just as well, because all of the app's sockets are non-blocking.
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
