#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ocl {

std::wstring toWide(std::string_view utf8);
std::string toUtf8(std::wstring_view wide);
std::filesystem::path u8path(std::string_view utf8);

std::string toLowerAscii(std::string_view s);
bool iequals(std::string_view a, std::string_view b);
bool startsWith(std::string_view s, std::string_view prefix);
bool endsWith(std::string_view s, std::string_view suffix);
bool istartsWith(std::string_view s, std::string_view prefix);
std::string trim(std::string_view s);
std::string trimRight(std::string_view s);
std::vector<std::string> splitLines(std::string_view text); // keeps no CR/LF; trailing empty line omitted
std::vector<std::string> splitWhitespace(std::string_view text);

/* UTF-8 iteration. Malformed bytes are yielded as U+FFFD and advance by one. */
uint32_t nextCodepoint(std::string_view s, size_t& i);
void appendUtf8(std::string& out, uint32_t cp);

/* Terminal helpers. */
std::string stripAnsi(std::string_view s);
bool hasAnsi(std::string_view s);
int codepointWidth(uint32_t cp);
int displayWidth(std::string_view s); // ignores ANSI CSI/OSC sequences and control chars
std::string truncateAnsi(std::string_view s, int maxWidth, std::string_view ellipsis = "…");
std::string padRight(std::string_view s, int width);
std::string padLeft(std::string_view s, int width);
int clampInt(int v, int lo, int hi);

} // namespace ocl
