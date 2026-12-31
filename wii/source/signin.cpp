// The code flow is based on spotify-wiiu's qrauth.cpp, (c) 2026 Nico Christmann,
// MIT License.
#include "signin.h"
#include <curl/curl.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstring>
#include "cJSON/cJSON.h"
#include "http.h"

#define DIR "sd:/apps/spwiitify"
#define SIGN_IN_FILE DIR "/sign-in.dat"
#define DEVICE_FILE DIR "/device-id.txt"

// The id librespot, and so Raspotify, signs in with.
#define CLIENT "client_id=65b708073fc0480ea92a077233ca87bd"

static std::string text(const cJSON *json, const char *name) {
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItem(json, name));
	return value ? value : "";
}

static int number(const cJSON *json, const char *name, int otherwise) {
	const cJSON *item = cJSON_GetObjectItem(json, name);
	return cJSON_IsNumber(item) ? item->valueint : otherwise;
}

static cJSON *post(const char *url, const std::string &form) {
	Bytes body;
	http_fetch(url, &form, body);
	return cJSON_ParseWithLength((const char *)body.data(), body.size());
}

static std::string escape(const std::string &value) {
	char *escaped = curl_easy_escape(nullptr, value.c_str(), value.size());
	std::string out = escaped ? escaped : "";
	curl_free(escaped);
	return out;
}

bool sign_in_with_code(const std::function<void(const std::string &, const std::string &)> &show,
		const std::function<bool()> &keep_going, std::string &token, std::string &error) {
	cJSON *reply = post("https://accounts.spotify.com/oauth2/device/authorize", CLIENT "&scope=streaming");
	if (!reply) {
		error = "Couldn't reach Spotify.";
		return false;
	}
	std::string secret = text(reply, "device_code"), code = text(reply, "user_code");
	std::string address = text(reply, "verification_uri");
	int wait = number(reply, "interval", 5);
	int left = number(reply, "expires_in", 300);
	std::string refusal = text(reply, "error");
	cJSON_Delete(reply);
	if (secret.empty() || code.empty() || address.empty()) {
		log_line("sign-in: no code (%s)", refusal.c_str());
		error = "Spotify didn't give a sign-in code.";
		return false;
	}
	show(address, code);

	std::string form = CLIENT "&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code"
		"&device_code=" + escape(secret);
	for (; left > 0; left -= wait) {
		for (int i = 0; i < wait * 10; i++) {
			if (!keep_going())
				return false;
			sleep_ms(100);
		}
		reply = post("https://accounts.spotify.com/api/token", form);
		if (!reply)
			continue; // a lost request; the code is still good
		token = text(reply, "access_token");
		refusal = text(reply, "error");
		cJSON_Delete(reply);
		if (!token.empty())
			return true;
		if (refusal == "slow_down") {
			wait += 5;
		} else if (refusal != "authorization_pending") {
			log_line("sign-in: %s", refusal.c_str());
			error = refusal == "access_denied" ? "Sign-in was cancelled." : "The code ran out.";
			return false;
		}
	}
	error = "The code ran out.";
	return false;
}

// File: length of name (1 byte), name, type (1 byte), secret.
bool load_sign_in(Credentials &out) {
	FILE *file = fopen(SIGN_IN_FILE, "rb");
	if (!file)
		return false;
	Bytes data(4096);
	data.resize(fread(data.data(), 1, data.size(), file));
	fclose(file);
	if (data.size() < 3 || data.size() <= (size_t)data[0] + 2)
		return false;
	size_t name = data[0];
	out.username.assign((char *)&data[1], name);
	out.auth_type = data[1 + name];
	out.auth_data.assign(data.begin() + 2 + name, data.end());
	return true;
}

static bool write_file(const char *path, const void *data, size_t size) {
	mkdir("sd:/apps", 0777);
	mkdir(DIR, 0777);
	FILE *file = fopen(path, "wb");
	if (!file)
		return false;
	bool ok = fwrite(data, 1, size, file) == size;
	return fclose(file) == 0 && ok;
}

bool save_sign_in(const Credentials &in) {
	if (in.username.size() > 255 || in.auth_data.empty())
		return false;
	Bytes data;
	data.push_back(in.username.size());
	data.insert(data.end(), in.username.begin(), in.username.end());
	data.push_back(in.auth_type);
	data.insert(data.end(), in.auth_data.begin(), in.auth_data.end());
	return write_file(SIGN_IN_FILE, data.data(), data.size());
}

void forget_sign_in() { remove(SIGN_IN_FILE); }

std::string device_id() {
	char id[41] = "";
	if (FILE *file = fopen(DEVICE_FILE, "r")) {
		size_t size = fread(id, 1, 40, file);
		id[size] = 0;
		fclose(file);
		if (strspn(id, "0123456789abcdef") == 40)
			return id;
	}
	static mbedtls_entropy_context entropy;
	static mbedtls_ctr_drbg_context random;
	mbedtls_entropy_init(&entropy);
	mbedtls_ctr_drbg_init(&random);
	u_char raw[20] = {};
	mbedtls_ctr_drbg_seed(&random, mbedtls_entropy_func, &entropy, nullptr, 0);
	mbedtls_ctr_drbg_random(&random, raw, sizeof(raw));
	mbedtls_ctr_drbg_free(&random);
	mbedtls_entropy_free(&entropy);
	for (int i = 0; i < 20; i++)
		snprintf(id + i * 2, 3, "%02x", raw[i]);
	write_file(DEVICE_FILE, id, 40);
	return id;
}
