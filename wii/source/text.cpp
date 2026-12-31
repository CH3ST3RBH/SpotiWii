#include "text.h"
#include <cstdint>

// Plain letters for U+00C0 to U+017F.
static const char LETTERS[] =
	"AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
	"AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLl"
	"LlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
static_assert(sizeof(LETTERS) == 0x180 - 0xC0 + 1);

std::string for_screen(const std::string &in) {
	std::string out;
	for (size_t i = 0; i < in.size();) {
		uint8_t first = in[i++];
		uint32_t code = first;
		int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
		if (more)
			code = first & (0x3F >> more);
		for (; more && i < in.size() && ((uint8_t)in[i] & 0xC0) == 0x80; more--)
			code = code << 6 | ((uint8_t)in[i++] & 0x3F);
		if (code >= 0x20 && code < 0x7F) out += (char)code;
		else if (code < 0x20) out += ' ';
		else if (code >= 0xC0 && code < 0x180) out += LETTERS[code - 0xC0];
		else if (code == 0x2018 || code == 0x2019) out += '\'';
		else if (code == 0x201C || code == 0x201D) out += '"';
		else if (code == 0x2013 || code == 0x2014) out += '-';
		else if (code == 0x2026) out += "...";
		else if (code == 0xA0) out += ' ';
		else out += '?';
	}
	return out;
}

std::vector<std::string> wrap(const std::string &text, int width, int max_lines) {
	std::vector<std::string> lines;
	size_t at = 0;
	while (at < text.size() && (int)lines.size() < max_lines) {
		size_t len = text.size() - at;
		if (len > (size_t)width) {
			if ((int)lines.size() == max_lines - 1) {
				lines.push_back(text.substr(at, width - 3) + "...");
				break;
			}
			size_t space = text.rfind(' ', at + width);
			len = space != std::string::npos && space > at ? space - at : width;
		}
		lines.push_back(text.substr(at, len));
		at += len;
		while (at < text.size() && text[at] == ' ')
			at++;
	}
	return lines;
}
