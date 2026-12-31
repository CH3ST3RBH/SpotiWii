// Signing in to Spotify, and remembering it on the SD card.
#pragma once
#include <functional>
#include <string>
#include "connect/credentials.h"

// Asks Spotify for a code, passes it to show(address, code), and waits until the
// person has entered it on Spotify's website. Fills token, or error on failure.
bool sign_in_with_code(const std::function<void(const std::string &, const std::string &)> &show,
	const std::function<bool()> &keep_going, std::string &token, std::string &error);

// The saved sign-in lets anyone who has the file use the account, like
// Raspotify's credentials.json. It isn't the password.
bool load_sign_in(Credentials &out);
bool save_sign_in(const Credentials &in);
void forget_sign_in();

// The id Spotify knows this Wii by. Made up once and then kept.
std::string device_id();
