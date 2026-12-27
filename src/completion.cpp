#include "runtime.hpp"

#include "builtins.hpp"
#include "pathutil.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>
#include <system_error>

namespace ocl {

namespace {

namespace fs = std::filesystem;

bool isSepTokenChar(char c) {
    return c == '|' || c == '&' || c == ';' || c == '<' || c == '>' || c == '(' || c == ')' || c == '{' || c == '}';
}

bool ciStarts(std::string_view text, std::string_view prefix) {
    return istartsWith(text, prefix);
}

std::vector<std::string> tokenizeBefore(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        size_t start = i;
        while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i > start) out.push_back(s.substr(start, i - start));
    }
    return out;
}

bool isRedirectWord(std::string_view w) {
    if (w == ">" || w == ">>" || w == "<" || w == "2>" || w == "2>>" || w == "&>" || w == "&>>") return true;
    return w.size() >= 2 && w.back() == '>' && (w.find_first_not_of("0123456789&>") == std::string::npos);
}

bool validAssignPrefix(std::string_view s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

std::vector<std::string> listExecutables(const std::string& pathValue, const std::string& prefix) {
    std::vector<std::string> names;
    std::set<std::string> seen;
    size_t start = 0;
    while (start <= pathValue.size()) {
        size_t semi = pathValue.find(';', start);
        std::string dir = semi == std::string::npos ? pathValue.substr(start) : pathValue.substr(start, semi - start);
        dir = trim(dir);
        if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
        if (!dir.empty()) {
            std::error_code ec;
            fs::directory_iterator it(u8path(dir), fs::directory_options::skip_permission_denied, ec);
            if (!ec) {
                for (const auto& de : it) {
                    std::error_code ec2;
                    if (!de.is_regular_file(ec2)) continue;
                    std::string name = pathUtf8(de.path().filename());
                    std::string low = toLowerAscii(name);
                    std::string base;
                    if (endsWith(low, ".exe") || endsWith(low, ".com") || endsWith(low, ".bat") || endsWith(low, ".cmd"))
                        base = name.substr(0, name.size() - 4);
                    else continue;
                    if (!ciStarts(base, prefix)) continue;
                    std::string key = toLowerAscii(base);
                    if (seen.insert(key).second) names.push_back(base);
                }
            }
        }
        if (semi == std::string::npos) break;
        start = semi + 1;
    }
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
        std::string la = toLowerAscii(a), lb = toLowerAscii(b);
        return la != lb ? la < lb : a < b;
    });
    return names;
}

std::string joinCandidates(const std::vector<std::string>& c) {
    std::string out;
    for (const auto& s : c) {
        if (!out.empty()) out.push_back('\n');
        out += s;
    }
    return out;
}

} // namespace

std::string Runtime::completeLine(const std::string& line, int cursor, int& replaceStart, int& replaceEnd) const {
    replaceStart = replaceEnd = cursor;
    cursor = clampInt(cursor, 0, static_cast<int>(line.size()));
    size_t cur = static_cast<size_t>(cursor);
    // Locate the token immediately before the cursor.  "${" stays together so
    // braced variable names are completed as a single token.
    size_t tokenStart = cur;
    while (tokenStart > 0) {
        char prev = line[tokenStart - 1];
        if (std::isspace(static_cast<unsigned char>(prev))) break;
        if (isSepTokenChar(prev)) {
            if (prev == '{' && tokenStart >= 2 && line[tokenStart - 2] == '$') {
                tokenStart -= 2;
                continue;
            }
            break;
        }
        --tokenStart;
    }
    replaceStart = static_cast<int>(tokenStart);
    replaceEnd = cursor;
    std::string token = line.substr(tokenStart, cur - tokenStart);

    // Segment before this token for command-position detection.
    size_t segStart = tokenStart;
    while (segStart > 0 && line[segStart - 1] != '|' && line[segStart - 1] != '&' && line[segStart - 1] != ';' &&
           line[segStart - 1] != '{' && line[segStart - 1] != '}' && line[segStart - 1] != '\n')
        --segStart;
    std::string before = line.substr(segStart, tokenStart - segStart);
    std::string trimmedBefore = trim(before);
    bool redirectTarget = !trimmedBefore.empty() &&
                          (trimmedBefore.back() == '>' || trimmedBefore.back() == '<');
    bool cmdPos = false;
    if (!redirectTarget) {
        auto words = tokenizeBefore(before);
        bool commandSeen = false;
        for (size_t i = 0; i < words.size(); ++i) {
            const std::string& w = words[i];
            if (isRedirectWord(w)) { ++i; continue; }
            size_t eq = w.find('=');
            if (eq != std::string::npos && validAssignPrefix(w.substr(0, eq))) continue;
            commandSeen = true;
            break;
        }
        cmdPos = !commandSeen;
    }

    // $VARIABLE completion.
    {
        size_t d = std::string::npos;
        if (!token.empty() && token[0] == '$') d = 0;
        else if (token.size() >= 2 && token[0] == '"' && token[1] == '$') d = 1;
        if (d != std::string::npos && token.find('/') == std::string::npos && token.find('\\') == std::string::npos) {
            std::string rest = token.substr(d + 1);
            bool braced = !rest.empty() && rest[0] == '{';
            std::string prefix = braced ? rest.substr(1) : rest;
            bool validPrefix = true;
            for (char c : prefix)
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) validPrefix = false;
            if (validPrefix) {
                std::set<std::string> names = {"PWD", "OLDPWD", "HOME", "PATH", "PATHEXT", "USERPROFILE", "USERNAME",
                                               "TEMP", "TMP", "COMSPEC", "OS", "CD"};
                for (const auto& kv : vars) names.insert(kv.first);
                for (const auto& kv : env) names.insert(kv.first);
                std::vector<std::string> cands;
                for (const auto& n : names) {
                    if (!ciStarts(n, prefix)) continue;
                    if (braced) cands.push_back(n + "}");
                    else if (std::isalpha(static_cast<unsigned char>(n[0])) || n[0] == '_') cands.push_back(n);
                }
                if (!cands.empty()) {
                    std::sort(cands.begin(), cands.end(), [](const std::string& a, const std::string& b) {
                        return toLowerAscii(a) < toLowerAscii(b);
                    });
                    cands.erase(std::unique(cands.begin(), cands.end()), cands.end());
                    replaceStart = static_cast<int>(tokenStart + static_cast<size_t>(d) + 1 + (braced ? 1 : 0));
                    return joinCandidates(cands);
                }
            }
        }
    }

    // In command position, an assignment prefix (NAME=value) completes as a path.
    if (cmdPos && !redirectTarget) {
        size_t eq = token.find('=');
        if (eq != std::string::npos && validAssignPrefix(token.substr(0, eq))) {
            size_t valueStart = tokenStart + eq + 1;
            std::string valueToken = token.substr(eq + 1);
            tokenStart = valueStart;
            token = valueToken;
            cmdPos = false;
        }
    }

    // Slash actions in command position.
    if (cmdPos && !redirectTarget && !token.empty() && token[0] == '/') {
        std::vector<std::string> cands;
        for (const auto& def : builtinRegistry()) {
            std::string full = std::string("/") + def.name;
            if (ciStarts(full, token)) cands.push_back(full);
        }
        if (!cands.empty()) {
            replaceStart = static_cast<int>(tokenStart + 1);
            return joinCandidates(cands);
        }
        // Otherwise let it fall through to path completion (absolute path).
        cmdPos = false;
    }

    bool hasPathSep = token.find('/') != std::string::npos || token.find('\\') != std::string::npos;
    if (cmdPos && !redirectTarget && !hasPathSep) {
        std::vector<std::string> cands;
        std::set<std::string> seen;
        auto add = [&](const std::string& n, bool prefixMatch) {
            if (prefixMatch && !ciStarts(n, token)) return;
            if (seen.insert(toLowerAscii(n)).second) cands.push_back(n);
        };
        for (const auto& def : builtinRegistry()) add(def.name, true);
        for (const auto& kv : aliases) add(kv.first, true);
        std::vector<std::string> builtinCount = cands;
        std::sort(builtinCount.begin(), builtinCount.end(), [](const std::string& a, const std::string& b) {
            std::string la = toLowerAscii(a), lb = toLowerAscii(b);
            return la != lb ? la < lb : a < b;
        });
        cands = builtinCount;
        for (const auto& exe : listExecutables(getEnv("PATH"), token)) {
            if (seen.insert(toLowerAscii(exe)).second) cands.push_back(exe);
        }
        if (!cands.empty()) return joinCandidates(cands);
        return {};
    }

    // Path completion.
    char quote = 0;
    if (!token.empty() && (token.front() == '\'' || token.front() == '"')) {
        quote = token.front();
        token.erase(token.begin());
        ++tokenStart;
    }
    (void)quote;
    bool tilde = false;
    std::string scan = token;
    if (scan == "~" || startsWith(scan, "~/") || startsWith(scan, "~\\")) tilde = true;
    std::string prefixOut, dirPart, basePart, dirToScan;
    if (tilde) {
        std::string rest = scan.size() > 1 ? scan.substr(2) : std::string();
        size_t sep = rest.find_last_of("/\\");
        dirPart = sep == std::string::npos ? "" : rest.substr(0, sep + 1);
        basePart = sep == std::string::npos ? rest : rest.substr(sep + 1);
        dirToScan = homeDirectory();
        if (!dirPart.empty()) dirToScan += "/" + dirPart;
        prefixOut = "~/" + dirPart;
    } else {
        size_t sep = scan.find_last_of("/\\");
        dirPart = sep == std::string::npos ? "" : scan.substr(0, sep + 1);
        basePart = sep == std::string::npos ? scan : scan.substr(sep + 1);
        dirToScan = dirPart.empty() ? cwd : ocl::resolvePath(cwd, dirPart);
        prefixOut = dirPart;
    }
    std::error_code ec;
    fs::directory_iterator it(u8path(dirToScan), fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        replaceStart = replaceEnd = static_cast<int>(tokenStart + token.size());
        return {};
    }
    struct Cand { std::string text; bool dir; };
    std::vector<Cand> items;
    for (const auto& de : it) {
        std::string name = pathUtf8(de.path().filename());
        if (name.empty()) continue;
        if (name[0] == '.' && (basePart.empty() || basePart[0] != '.')) continue;
        if (!ciStarts(name, basePart)) continue;
        std::error_code ec2;
        bool isDir = de.is_directory(ec2);
        std::string disp = prefixOut + name + (isDir ? "/" : "");
        if (displayWidth(disp) == 0) continue;
        items.push_back({disp, isDir});
    }
    std::sort(items.begin(), items.end(), [](const Cand& a, const Cand& b) {
        if (a.dir != b.dir) return a.dir > b.dir;
        std::string la = toLowerAscii(a.text), lb = toLowerAscii(b.text);
        return la != lb ? la < lb : a.text < b.text;
    });
    std::vector<std::string> cands;
    for (const auto& c : items) cands.push_back(c.text);
    replaceStart = static_cast<int>(tokenStart);
    replaceEnd = cursor;
    return joinCandidates(cands);
}

} // namespace ocl
