#include "thread.h"
#include <atomic>
#include <mutex>
#include <utility>
#include <vector>
#include "util.h"

static constexpr u32 STACK = 128 * 1024;
static constexpr u8 PRIORITY = 60;
static std::atomic<int> detached{0};

static void *start(void *arg) {
	std::function<void()> *work = (std::function<void()> *)arg;
	(*work)();
	delete work;
	return nullptr;
}

// libogc can't detach a thread, and one that is never joined keeps its stack
// for good. So finished ones are listed here and joined by the next call.
static std::mutex finished_mutex;
static std::vector<lwp_t> finished;

static void *start_detached(void *arg) {
	start(arg);
	std::lock_guard<std::mutex> lock(finished_mutex);
	finished.push_back(LWP_GetSelf());
	detached--;
	return nullptr;
}

static void join_finished() {
	std::vector<lwp_t> ids;
	{
		std::lock_guard<std::mutex> lock(finished_mutex);
		ids.swap(finished);
	}
	for (lwp_t id : ids)
		LWP_JoinThread(id, nullptr);
}

Thread::Thread(std::function<void()> work) {
	auto *copy = new std::function<void()>(std::move(work));
	if (LWP_CreateThread(&id_, start, copy, nullptr, STACK, PRIORITY) < 0) {
		log_line("out of threads");
		id_ = LWP_THREAD_NULL;
		delete copy;
	}
}

Thread &Thread::operator=(Thread &&other) noexcept {
	join();
	id_ = std::exchange(other.id_, LWP_THREAD_NULL);
	return *this;
}

void Thread::join() {
	if (joinable() && id_ != LWP_GetSelf())
		LWP_JoinThread(id_, nullptr);
	id_ = LWP_THREAD_NULL;
}

void Thread::run_detached(std::function<void()> work) {
	join_finished();
	auto *copy = new std::function<void()>(std::move(work));
	lwp_t id;
	detached++;
	if (LWP_CreateThread(&id, start_detached, copy, nullptr, STACK, PRIORITY) < 0) {
		log_line("out of threads");
		detached--;
		delete copy;
	}
}

int Thread::detached_count() { return detached; }
