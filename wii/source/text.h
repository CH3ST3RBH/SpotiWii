// Fits text to the Wii's plain screen font.
#pragma once
#include <string>
#include <vector>

// Turns UTF-8 into plain ASCII: accents are dropped, and anything else the font
// doesn't have becomes a question mark.
std::string for_screen(const std::string &utf8);
// Splits at spaces into at most max_lines lines, ending in ... if cut short.
std::vector<std::string> wrap(const std::string &text, int width, int max_lines);
