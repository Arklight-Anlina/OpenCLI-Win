#include "pathutil.hpp"

#include "utf8.hpp"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <system_error>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ocl {

std::string pathUtf8(const std::filesystem::path& p) { return toUtf8(p.wstring()); }

bool hasWildcard(std::string_view pattern) {
    return pattern.find_first_of("*?[") != std::string_view::npos;
}

namespace {

uint32_t foldCp(uint32_t cp, bool ci) {
    if (!ci) return cp;
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    if (cp < 128) return cp;
    wchar_t w = static_cast<wchar_t>(cp);
    wchar_t l = std::towlower(w);
    return static_cast<uint32_t>(l);
}

std::vector<uint32_t> decodeCps(std::string_view s, bool ci) {
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) out.push_back(foldCp(nextCodepoint(s, i), ci));
    return out;
}

// Match one character class starting at pat[p] == '['. Returns end index (past ']') or npos.
size_t matchClass(const std::vector<uint32_t>& pat, size_t p, uint32_t cp, bool& matched) {
    matched = false;
    size_t q = p + 1;
    if (q >= pat.size()) return std::string::npos;
    bool negate = false;
    if (pat[q] == '!' || pat[q] == '^') { negate = true; ++q; }
    bool any = false;
    bool first = true;
    while (q < pat.size()) {
        if (pat[q] == ']' && !first) { matched = any != negate; return q + 1; }
        first = false;
        uint32_t lo = pat[q];
        if (q + 2 < pat.size() && pat[q + 1] == '-' && pat[q + 2] != ']') {
            uint32_t hi = pat[q + 2];
            if (cp >= lo && cp <= hi) any = true;
            q += 3;
        } else {
            if (cp == lo) any = true;
            ++q;
        }
    }
    return std::string::npos;
}

} // namespace

bool wildcardMatch(std::string_view text, std::string_view pattern, bool caseInsensitive) {
    auto t = decodeCps(text, caseInsensitive);
    auto p = decodeCps(pattern, caseInsensitive);
    size_t ti = 0, pi = 0, starP = std::string::npos, starT = 0;
    while (ti < t.size()) {
        if (pi < p.size() && p[pi] == '*') {
            starP = pi++;
            starT = ti;
            continue;
        }
        if (pi < p.size() && p[pi] == '?') { ++pi; ++ti; continue; }
        if (pi < p.size() && p[pi] == '[') {
            bool matched = false;
            size_t next = matchClass(p, pi, t[ti], matched);
            if (next != std::string::npos) {
                if (matched) { pi = next; ++ti; continue; }
            } else if (t[ti] == '[') {
                ++pi; ++ti; continue;
            }
        } else if (pi < p.size() && p[pi] == '\\' && pi + 1 < p.size()) {
            if (p[pi + 1] == t[ti]) { pi += 2; ++ti; continue; }
        } else if (pi < p.size() && p[pi] == t[ti]) {
            ++pi; ++ti; continue;
        }
        if (starP != std::string::npos) {
            pi = starP + 1;
            ti = ++starT;
            continue;
        }
        return false;
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

std::vector<std::string> expandGlob(std::string_view pattern, const std::string& baseDir) {
    std::vector<std::string> results;
    if (!hasWildcard(pattern)) return results;
    std::string pat(pattern);
    size_t sep = pat.find_last_of("/\\");
    std::string prefix = sep == std::string::npos ? "" : pat.substr(0, sep + 1);
    std::string parent = sep == std::string::npos ? "." : pat.substr(0, sep);
    std::string filePat = sep == std::string::npos ? pat : pat.substr(sep + 1);
    if (parent.empty() && sep == 0) parent = pat.substr(0, 1); // "/" or "\"
    if (parent.empty()) parent = ".";
    if (hasWildcard(parent)) return results;
    std::error_code ec;
    std::filesystem::path dirPath = u8path(parent);
    if (!baseDir.empty()) dirPath = u8path(resolvePath(baseDir, parent));
    std::filesystem::directory_iterator it(dirPath, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) return results;
    std::vector<std::string> names;
    for (const auto& entry : it) {
        std::error_code ec2;
        std::string name = pathUtf8(entry.path().filename());
        if (wildcardMatch(name, filePat, true)) names.push_back(std::move(name));
    }
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
        return toLowerAscii(a) < toLowerAscii(b);
    });
    for (const auto& name : names) results.push_back(prefix + name);
    return results;
}

std::string homeDirectory() {
    wchar_t buf[32768];
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, 32768);
    if (n > 0 && n < 32768) return toUtf8(std::wstring_view(buf, n));
    n = GetEnvironmentVariableW(L"HOME", buf, 32768);
    if (n > 0 && n < 32768) return toUtf8(std::wstring_view(buf, n));
    return "C:\\Users";
}

std::string preferredPath(const std::string& path) {
    std::filesystem::path p = u8path(path);
    std::string s = pathUtf8(p.lexically_normal().make_preferred());
    for (char& c : s)
        if (c == '/') c = '\\';
    return s;
}

std::string resolvePath(const std::string& cwd, std::string_view input) {
    if (input.empty()) return preferredPath(cwd);
    std::filesystem::path p = u8path(input);
    std::filesystem::path abs = p.is_absolute() ? p : (u8path(cwd) / p);
    return preferredPath(pathUtf8(abs.lexically_normal()));
}

bool readFileBytes(const std::string& path, std::string& out, std::string& error) {
    out.clear();
    std::ifstream in(u8path(path), std::ios::binary);
    if (!in) {
        error = "cannot open '" + path + "' for reading";
        return false;
    }
    in.seekg(0, std::ios::end);
    std::streamoff size = in.tellg();
    in.seekg(0, std::ios::beg);
    if (size > 0) {
        out.resize(static_cast<size_t>(size));
        in.read(out.data(), size);
        out.resize(static_cast<size_t>(in.gcount()));
    }
    return true;
}

bool writeFileBytes(const std::string& path, std::string_view data, bool append, std::string& error) {
    std::ofstream out(u8path(path), std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    if (!out) {
        error = "cannot open '" + path + "' for writing";
        return false;
    }
    if (!data.empty()) out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) {
        error = "failed while writing '" + path + "'";
        return false;
    }
    return true;
}

std::string formatSize(unsigned long long bytes, bool human) {
    if (!human) return std::to_string(bytes);
    static const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) { v /= 1024.0; ++u; }
    char buf[64];
    if (u == 0) snprintf(buf, sizeof(buf), "%.0f%s", v, units[u]);
    else snprintf(buf, sizeof(buf), "%.1f%s", v, units[u]);
    return buf;
}

std::string trimTrailingNewlines(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

} // namespace ocl
