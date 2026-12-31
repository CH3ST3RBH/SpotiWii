// What Spotify needs to sign a person in.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Credentials {
	std::string username;
	std::string device_id; // 40 hex digits, made up once per Wii
	std::vector<uint8_t> auth_data;
	uint8_t auth_type = 1; // 1: saved sign-in, 3: one-time token
};
