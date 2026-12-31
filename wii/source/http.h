// HTTPS requests. Every server's certificate is checked.
#pragma once
#include <curl/curl.h>
#include <atomic>
#include <string>
#include "util.h"

void http_init();
// Applies the settings every connection needs. Use for any new curl handle.
void http_secure(CURL *curl);

// Runs a request. If it fails, logs where it was going, how long it took, and the
// steps curl got through. Web addresses' private parts stay out of the log.
CURLcode http_perform(CURL *curl);

// Fetches url, or posts form to it when form isn't null. Fills body and returns
// the HTTP status, or 0 when the server couldn't be reached.
long http_fetch(const std::string &url, const std::string *form, Bytes &body);

// Reads parts of one file, keeping the connection open between parts.
class RangeReader {
public:
	explicit RangeReader(const std::string &url);
	~RangeReader();
	// Returns false on failure or once *stop is true. Sets file_size().
	bool read(size_t start, size_t len, Bytes &out, const std::atomic<bool> *stop);
	size_t file_size() const { return file_size_; }

private:
	CURL *curl_;
	size_t file_size_ = 0;
};
