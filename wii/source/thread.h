// Like std::thread, but with a stack big enough for secure connections.
// The Wii's default is too small, and overflowing it corrupts memory silently.
#pragma once
#include <functional>
#include <ogc/lwp.h>

class Thread {
public:
	Thread() = default;
	explicit Thread(std::function<void()> work);
	Thread(Thread &&other) noexcept { *this = std::move(other); }
	Thread &operator=(Thread &&other) noexcept;
	~Thread() { join(); }
	bool joinable() const { return id_ != LWP_THREAD_NULL; }
	void join();
	// Runs work to its end without anyone waiting for it.
	static void run_detached(std::function<void()> work);
	// How many run_detached() calls haven't finished.
	static int detached_count();

private:
	lwp_t id_ = LWP_THREAD_NULL;
};
