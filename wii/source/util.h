#pragma once
#include <cstdint>
#include <string>
#include <vector>

using Bytes = std::vector<uint8_t>;

// Writes to the screen's log and, when it's open, sd:/apps/spwiitify/log.txt.
// Never pass sign-in details, keys or full web addresses.
void log_line(const char *format, ...) __attribute__((format(printf, 1, 2)));
void log_open_file(const char *path);
void sleep_ms(int ms);
uint32_t now_ms();
// Seconds since 1970 in UTC. The Wii's own clock runs on local time, so this
// follows the web servers' clock once one has answered.
int64_t unix_time();
void set_unix_time(int64_t seconds);
