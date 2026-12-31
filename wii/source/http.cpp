#include "http.h"
#include <cstdio>
#include <cstdlib>
#include <strings.h>
#include "ca_certs.h"

#ifdef SPWIITIFY_TEST
// Sends every request to tests/fake_spotify.py and trusts only its certificate.
#include "test_server.h"
#define ca_certs TEST_CERT
static curl_slist test_hosts[2] = {{(char *)"*:443:127.0.0.1", &test_hosts[1]}, {(char *)"*:4070:127.0.0.1", nullptr}};
#endif

void http_init() { curl_global_init(CURL_GLOBAL_ALL); }

static size_t read_date(char *data, size_t size, size_t count, void *) {
	std::string line(data, size * count);
	if (!strncasecmp(line.c_str(), "date:", 5)) {
		time_t now = curl_getdate(line.c_str() + 5, nullptr);
		if (now > 0)
			set_unix_time(now);
	}
	return size * count;
}

void http_secure(CURL *curl) {
	curl_blob certs = {(void *)ca_certs, sizeof(ca_certs), CURL_BLOB_NOCOPY};
	curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &certs);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "Spwiitify");
	curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, read_date);
#ifdef SPWIITIFY_TEST
	curl_easy_setopt(curl, CURLOPT_RESOLVE, test_hosts);
#endif
#ifdef CURL_DEBUG
	curl_easy_setopt(curl, CURLOPT_VERBOSE, 1L);
#endif
}

static size_t append_bytes(char *data, size_t size, size_t count, void *user) {
	Bytes *out = (Bytes *)user;
	out->insert(out->end(), data, data + size * count);
	return size * count;
}

long http_fetch(const std::string &url, const std::string *form, Bytes &body) {
	CURL *curl = curl_easy_init();
	if (!curl)
		return 0;
	http_secure(curl);
	curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_bytes);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
	if (form)
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, form->c_str());
	long status = 0;
	CURLcode code = curl_easy_perform(curl);
	if (code == CURLE_OK)
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
	else
		log_line("web request: %s", curl_easy_strerror(code));
	curl_easy_cleanup(curl);
	return status;
}

static size_t find_size(char *data, size_t size, size_t count, void *user) {
	std::string line(data, size * count);
	size_t slash = line.rfind('/');
	if (!strncasecmp(line.c_str(), "content-range:", 14) && slash != std::string::npos)
		*(size_t *)user = strtoul(line.c_str() + slash + 1, nullptr, 10);
	return size * count;
}

static int should_stop(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
	const std::atomic<bool> *stop = (const std::atomic<bool> *)user;
	return stop && stop->load();
}

RangeReader::RangeReader(const std::string &url) : curl_(curl_easy_init()) {
	if (!curl_)
		return;
	http_secure(curl_);
	curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
	curl_easy_setopt(curl_, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(curl_, CURLOPT_FAILONERROR, 1L);
	curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 30L);
	curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, append_bytes);
	curl_easy_setopt(curl_, CURLOPT_HEADERFUNCTION, find_size);
	curl_easy_setopt(curl_, CURLOPT_HEADERDATA, &file_size_);
	curl_easy_setopt(curl_, CURLOPT_XFERINFOFUNCTION, should_stop);
	curl_easy_setopt(curl_, CURLOPT_NOPROGRESS, 0L);
}

RangeReader::~RangeReader() {
	if (curl_)
		curl_easy_cleanup(curl_);
}

bool RangeReader::read(size_t start, size_t len, Bytes &out, const std::atomic<bool> *stop) {
	if (!curl_)
		return false;
	char range[48];
	snprintf(range, sizeof(range), "%u-%u", (unsigned)start, (unsigned)(start + len - 1));
	curl_easy_setopt(curl_, CURLOPT_RANGE, range);
	curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &out);
	curl_easy_setopt(curl_, CURLOPT_XFERINFODATA, stop);
	for (int attempt = 0; attempt < 3; attempt++) {
		out.clear();
		CURLcode code = curl_easy_perform(curl_);
		if (code == CURLE_OK && !out.empty())
			return true;
		if (stop && stop->load())
			return false;
		log_line("sound download: %s", curl_easy_strerror(code));
		sleep_ms(500);
	}
	return false;
}
