#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ocl {

/* UTF-8 conversion of a std::filesystem::path (C++20 u8string returns char8_t). */
std::string pathUtf8(const std::filesystem::path& p);

bool hasWildcard(std::string_view pattern);
bool wildcardMatch(std::string_view text, std::string_view pattern, bool caseInsensitive);
/* Expand a wildcard pattern to sorted matching paths.  Relative patterns are
 * resolved against baseDir when non-empty, otherwise against the process cwd;
 * returned matches keep the pattern's relative/absolute spelling. */
std::vector<std::string> expandGlob(std::string_view pattern, const std::string& baseDir = {});
std::string homeDirectory();
std::string resolvePath(const std::string& cwd, std::string_view input);
std::string preferredPath(const std::string& path); // canonical display separators, backslash on Windows
bool readFileBytes(const std::string& path, std::string& out, std::string& error);
bool writeFileBytes(const std::string& path, std::string_view data, bool append, std::string& error);
std::string formatSize(unsigned long long bytes, bool human);
std::string trimTrailingNewlines(std::string s);

} // namespace ocl
