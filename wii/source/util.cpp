#include "util.h"
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <unistd.h>

static std::mutex log_mutex;
static FILE *log_file;
static std::atomic<int> clock_error{0};

void log_open_file(const char *path) {
	std::lock_guard<std::mutex> hold(log_mutex);
	log_file = fopen(path, "w");
}

void log_line(const char *format, ...) {
	char line[256];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	std::lock_guard<std::mutex> hold(log_mutex);
	SYS_Report("%s\n", line);
	if (log_file) {
		fprintf(log_file, "%s\n", line);
		fflush(log_file);
	}
}

void sleep_ms(int ms) { usleep(ms * 1000); }
uint32_t now_ms() { return (uint32_t)ticks_to_millisecs(gettime()); }
int64_t unix_time() { return time(nullptr) + clock_error; }
void set_unix_time(int64_t seconds) { clock_error = (int)(seconds - time(nullptr)); }
