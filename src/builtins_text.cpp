#include "builtins_impl.hpp"

#include "pathutil.hpp"
#include "process.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <optional>
#include <regex>
#include <set>
#include <sstream>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ocl::bi {

namespace fs = std::filesystem;

namespace {

bool readInputFile(const Invocation& inv, const std::string& path, std::string& data) {
    std::string error;
    if (!readFileBytes(inv.rt.resolvePath(path), data, error)) {
        err(const_cast<Invocation&>(inv), error);
        return false;
    }
    return true;
}

bool endsWithNewline(const std::string& s) { return !s.empty() && s.back() == '\n'; }

std::string escapeRegex(std::string_view s) {
    static const std::string special = R"(\.^$|()[]{}*+?)";
    std::string out;
    for (char c : s) {
        if (special.find(c) != std::string::npos) out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

std::string interpretEscapes(std::string_view s, bool& stop) {
    std::string out;
    stop = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) { out.push_back(s[i]); continue; }
        char c = s[++i];
        switch (c) {
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case 'r': out.push_back('\r'); break;
        case 'a': out.push_back('\a'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'v': out.push_back('\v'); break;
        case 'e': case 'E': out.push_back('\x1b'); break;
        case '\\': out.push_back('\\'); break;
        case 'c': stop = true; return out;
        case 'x': {
            int value = 0, digits = 0;
            while (digits < 2 && i + 1 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1]))) {
                char h = s[++i];
                value = value * 16 + (std::isdigit(static_cast<unsigned char>(h)) ? h - '0' : (std::tolower(static_cast<unsigned char>(h)) - 'a' + 10));
                ++digits;
            }
            if (digits == 0) { out += "\\x"; }
            else out.push_back(static_cast<char>(value));
            break;
        }
        case '0': case '1': case '2': case '3': case '4': case '5': case '6': case '7': {
            int value = c - '0', digits = 1;
            while (digits < 3 && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7') {
                value = value * 8 + (s[++i] - '0');
                ++digits;
            }
            out.push_back(static_cast<char>(value & 0xFF));
            break;
        }
        default: out.push_back('\\'); out.push_back(c); break;
        }
    }
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// echo
// ---------------------------------------------------------------------------

int cmd_echo(Invocation& inv) {
    bool newline = true, escapes = false;
    size_t i = 1;
    for (; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (a.size() < 2 || a[0] != '-') break;
        bool ok = true;
        for (size_t k = 1; k < a.size(); ++k)
            if (a[k] != 'n' && a[k] != 'e' && a[k] != 'E') { ok = false; break; }
        if (!ok) break;
        for (size_t k = 1; k < a.size(); ++k) {
            if (a[k] == 'n') newline = false;
            else if (a[k] == 'e') escapes = true;
            else escapes = false;
        }
    }
    std::string joined;
    for (size_t k = i; k < inv.args.size(); ++k) {
        if (k > i) joined.push_back(' ');
        joined += inv.args[k];
    }
    bool stop = false;
    if (escapes) joined = interpretEscapes(joined, stop);
    inv.out += joined;
    if (newline && !stop) inv.out.push_back('\n');
    return 0;
}

// ---------------------------------------------------------------------------
// cat
// ---------------------------------------------------------------------------

// 0 = no numbering, 1 = number every line (-n), 2 = number non-blank lines (-b)
int cmd_cat(Invocation& inv) {
    int numberMode = 0;
    std::vector<std::string> files;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && (a == "-n" || a == "--number")) { numberMode = 1; continue; }
        if (opts && a == "-b") { numberMode = 2; continue; }
        files.push_back(a);
    }
    int status = 0;
    long long lineNo = 1;
    bool atLineStart = true;
    auto emit = [&](const std::string& data) {
        if (numberMode == 0) { inv.out += data; return; }
        for (char c : data) {
            if (atLineStart) {
                atLineStart = false;
                if (numberMode == 1 || c != '\n') {
                    std::string num = std::to_string(lineNo++);
                    std::string padded(6 > num.size() ? 6 - num.size() : 0, ' ');
                    std::string token = padded + num + "\t";
                    if (inv.color) inv.out += paint(token, fg(inv.rt.theme.muted), true);
                    else inv.out += token;
                }
            }
            inv.out.push_back(c);
            if (c == '\n') atLineStart = true;
        }
    };
    if (files.empty()) {
        emit(inv.input);
        return 0;
    }
    for (const auto& f : files) {
        std::string data, error;
        if (!readFileBytes(inv.rt.resolvePath(f), data, error)) {
            err(inv, error);
            status = 1;
            continue;
        }
        emit(data);
    }
    return status;
}

// ---------------------------------------------------------------------------
// head / tail
// ---------------------------------------------------------------------------

namespace {

struct CountMode {
    bool bytes = false;
    long long count = 10;
    std::vector<std::string> files;
};

bool parseCountArgs(Invocation& inv, CountMode& cm) {
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() >= 2 && a[0] == '-') {
            std::string arg = a.substr(1);
            bool isBytes = false;
            if (arg == "n" || arg == "c") {
                if (i + 1 >= inv.args.size()) { err(inv, "option '-" + arg + "' requires a number"); return false; }
                isBytes = arg == "c";
                if (!parseInt(inv.args[++i], cm.count) || cm.count < 0) {
                    err(inv, "invalid count '" + inv.args[i] + "'");
                    return false;
                }
            } else if (startsWith(arg, "n") || startsWith(arg, "c")) {
                isBytes = arg[0] == 'c';
                if (!parseInt(arg.substr(1), cm.count) || cm.count < 0) {
                    err(inv, "invalid count '" + arg.substr(1) + "'");
                    return false;
                }
            } else {
                err(inv, "unknown option '" + a + "'");
                return false;
            }
            cm.bytes = isBytes;
            continue;
        }
        cm.files.push_back(a);
    }
    return true;
}

std::string headText(const std::string& data, long long n, bool bytes) {
    if (bytes) return data.substr(0, static_cast<size_t>(std::min<long long>(n, static_cast<long long>(data.size()))));
    if (n <= 0) return {};
    long long seen = 0;
    for (size_t i = 0; i < data.size(); ++i) {
        if (data[i] == '\n' && ++seen == n) return data.substr(0, i + 1);
    }
    return data;
}

std::string tailText(const std::string& data, long long n, bool bytes) {
    if (bytes) {
        size_t take = static_cast<size_t>(std::min<long long>(n, static_cast<long long>(data.size())));
        return data.substr(data.size() - take);
    }
    if (n <= 0) return {};
    auto lines = splitLines(data);
    if (static_cast<long long>(lines.size()) <= n) return data;
    size_t start = lines.size() - static_cast<size_t>(n);
    std::string out;
    for (size_t k = start; k < lines.size(); ++k) {
        out += lines[k];
        if (k + 1 < lines.size() || endsWithNewline(data)) out.push_back('\n');
    }
    return out;
}

void emitWithHeaders(Invocation& inv, bool multi, const std::string& name, bool first, const std::string& text) {
    if (multi && !name.empty()) {
        if (!first) inv.out += "\n";
        std::string h = "==> " + name + " <==";
        if (inv.color) inv.out += paint(h, fg(inv.rt.theme.accent2, true), true) + "\n";
        else inv.out += h + "\n";
    }
    inv.out += text;
}

} // namespace

int cmd_head(Invocation& inv) {
    CountMode cm;
    if (!parseCountArgs(inv, cm)) return 1;
    if (cm.files.empty()) {
        emitWithHeaders(inv, false, "", true, headText(inv.input, cm.count, cm.bytes));
        return 0;
    }
    int status = 0;
    bool multi = cm.files.size() > 1;
    bool first = true;
    for (const auto& f : cm.files) {
        std::string data, error;
        if (!readFileBytes(inv.rt.resolvePath(f), data, error)) { err(inv, error); status = 1; continue; }
        emitWithHeaders(inv, multi, f, first, headText(data, cm.count, cm.bytes));
        first = false;
    }
    return status;
}

int cmd_tail(Invocation& inv) {
    CountMode cm;
    if (!parseCountArgs(inv, cm)) return 1;
    if (cm.files.empty()) {
        emitWithHeaders(inv, false, "", true, tailText(inv.input, cm.count, cm.bytes));
        return 0;
    }
    int status = 0;
    bool multi = cm.files.size() > 1;
    bool first = true;
    for (const auto& f : cm.files) {
        std::string data, error;
        if (!readFileBytes(inv.rt.resolvePath(f), data, error)) { err(inv, error); status = 1; continue; }
        emitWithHeaders(inv, multi, f, first, tailText(data, cm.count, cm.bytes));
        first = false;
    }
    return status;
}

// ---------------------------------------------------------------------------
// wc
// ---------------------------------------------------------------------------

int cmd_wc(Invocation& inv) {
    bool l = false, w = false, c = false;
    std::vector<std::string> files;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') {
            bool ok = true;
            for (size_t k = 1; k < a.size(); ++k) {
                if (a[k] == 'l') l = true;
                else if (a[k] == 'w') w = true;
                else if (a[k] == 'c' || a[k] == 'm') c = true;
                else ok = false;
            }
            if (!ok) { err(inv, "unknown option '" + a + "'"); return 1; }
            continue;
        }
        files.push_back(a);
    }
    if (!l && !w && !c) l = w = c = true;
    struct Row { unsigned long long lines = 0, words = 0, bytes = 0; std::string name; bool valid = true; };
    auto measure = [&](const std::string& data, Row& row) {
        row.bytes = data.size();
        bool inWord = false;
        for (unsigned char ch : data) {
            if (ch == '\n') ++row.lines;
            if (std::isspace(ch)) inWord = false;
            else if (!inWord) { inWord = true; ++row.words; }
        }
    };
    std::vector<Row> rows;
    int status = 0;
    if (files.empty()) {
        Row r;
        measure(inv.input, r);
        rows.push_back(r);
    } else {
        for (const auto& f : files) {
            std::string data, error;
            if (!readFileBytes(inv.rt.resolvePath(f), data, error)) { err(inv, error); status = 1; continue; }
            Row r;
            r.name = f;
            measure(data, r);
            rows.push_back(r);
        }
        if (rows.size() > 1) {
            Row total;
            for (const auto& r : rows) { total.lines += r.lines; total.words += r.words; total.bytes += r.bytes; }
            total.name = "total";
            rows.push_back(total);
        }
    }
    unsigned long long maxVal = 0;
    for (const auto& r : rows) {
        if (l) maxVal = std::max(maxVal, r.lines);
        if (w) maxVal = std::max(maxVal, r.words);
        if (c) maxVal = std::max(maxVal, r.bytes);
    }
    int width = static_cast<int>(std::to_string(maxVal).size());
    for (const auto& r : rows) {
        std::string outLine;
        auto addField = [&](unsigned long long v) {
            std::string num = std::to_string(v);
            outLine.append(static_cast<size_t>(std::max(0, width - static_cast<int>(num.size()))), ' ');
            outLine += num;
        };
        bool firstField = true;
        auto sep = [&]() { if (!firstField) outLine.push_back(' '); firstField = false; };
        if (l) { sep(); addField(r.lines); }
        if (w) { sep(); addField(r.words); }
        if (c) { sep(); addField(r.bytes); }
        if (!r.name.empty()) {
            outLine.push_back(' ');
            if (inv.color) outLine += paint(r.name, fg(inv.rt.theme.muted), true);
            else outLine += r.name;
        }
        inv.out += outLine + "\n";
    }
    return status;
}

// ---------------------------------------------------------------------------
// grep
// ---------------------------------------------------------------------------

int cmd_grep(Invocation& inv) {
    bool icase = false, invert = false, lineNo = false, countOnly = false, listFiles = false, quiet = false, fixed = false;
    std::vector<std::string> patterns;
    size_t i = 1;
    for (; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (a == "--") { ++i; break; }
        if (a.size() < 2 || a[0] != '-') break;
        bool consumed = false;
        for (size_t k = 1; k < a.size(); ++k) {
            char opt = a[k];
            switch (opt) {
            case 'i': icase = true; break;
            case 'v': invert = true; break;
            case 'n': lineNo = true; break;
            case 'c': countOnly = true; break;
            case 'l': listFiles = true; break;
            case 'q': quiet = true; break;
            case 'F': fixed = true; break;
            case 'E': case 'G': break; // regex is the default engine
            case 'e': {
                if (k + 1 < a.size()) { patterns.push_back(a.substr(k + 1)); k = a.size(); }
                else {
                    if (i + 1 >= inv.args.size()) { err(inv, "option '-e' requires a pattern"); return 2; }
                    patterns.push_back(inv.args[++i]);
                }
                consumed = true;
                break;
            }
            default:
                err(inv, std::string("unknown option '-") + opt + "'");
                return 2;
            }
            if (consumed) break;
        }
    }
    if (patterns.empty()) {
        if (i >= inv.args.size()) {
            err(inv, "usage: grep [-ivnclqFE] [-e PATTERN]... PATTERN [FILE...]");
            return 2;
        }
        patterns.push_back(inv.args[i++]);
    }
    std::vector<std::string> files;
    for (; i < inv.args.size(); ++i) files.push_back(inv.args[i]);
    std::vector<std::regex> regexes;
    try {
        auto flags = std::regex_constants::ECMAScript | (icase ? std::regex_constants::icase : std::regex_constants::ECMAScript);
        for (const auto& p : patterns) regexes.emplace_back(fixed ? escapeRegex(p) : p, flags);
    } catch (const std::regex_error& e) {
        err(inv, std::string("invalid regular expression: ") + e.what());
        return 2;
    }
    const Theme& th = inv.rt.theme;
    bool showNames = files.size() > 1;
    bool anySelected = false;
    bool hadError = false;

    struct Source { std::string name; const std::string* data; };
    std::vector<Source> sources;
    std::vector<std::string> storage;
    if (files.empty()) {
        sources.push_back({"", &inv.input});
    } else {
        storage.resize(files.size());
        for (size_t k = 0; k < files.size(); ++k) {
            std::string error;
            if (!readFileBytes(inv.rt.resolvePath(files[k]), storage[k], error)) {
                err(inv, error);
                hadError = true;
                continue;
            }
            sources.push_back({files[k], &storage[k]});
        }
    }
    for (const auto& src : sources) {
        auto lines = splitLines(*src.data);
        long long selectedCount = 0;
        std::string fileOut;
        for (size_t ln = 0; ln < lines.size(); ++ln) {
            const std::string& text = lines[ln];
            std::vector<std::pair<size_t, size_t>> ranges;
            for (const auto& re : regexes) {
                for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) {
                    size_t pos = static_cast<size_t>(it->position(0));
                    size_t len = static_cast<size_t>(it->length(0));
                    if (len > 0) ranges.emplace_back(pos, len);
                }
            }
            bool matched = !ranges.empty();
            bool selected = invert ? !matched : matched;
            if (!selected) continue;
            anySelected = true;
            ++selectedCount;
            if (quiet) return 0;
            if (listFiles) break;
            if (countOnly) continue;
            std::string prefix;
            if (showNames) {
                prefix += inv.color ? paint(src.name, fg(th.accent2, true), true) : src.name;
                prefix += inv.color ? paint(":", fg(th.muted), true) : ":";
            }
            if (lineNo) {
                std::string num = std::to_string(ln + 1);
                prefix += inv.color ? paint(num, fg(th.success), true) : num;
                prefix += inv.color ? paint(":", fg(th.muted), true) : ":";
            }
            std::string body;
            if (invert || !inv.color || ranges.empty()) {
                body = text;
            } else {
                std::sort(ranges.begin(), ranges.end());
                std::vector<std::pair<size_t, size_t>> merged;
                for (const auto& r : ranges) {
                    if (!merged.empty() && r.first <= merged.back().first + merged.back().second) {
                        size_t end = std::max(merged.back().first + merged.back().second, r.first + r.second);
                        merged.back().second = end - merged.back().first;
                    } else merged.push_back(r);
                }
                size_t pos = 0;
                for (const auto& r : merged) {
                    if (r.first > text.size()) break;
                    body += text.substr(pos, r.first - pos);
                    size_t len = std::min(r.second, text.size() - r.first);
                    body += paint(text.substr(r.first, len), fg(th.warn, true), true);
                    pos = r.first + len;
                }
                body += text.substr(std::min(pos, text.size()));
            }
            fileOut += prefix + body + "\n";
        }
        if (quiet) continue;
        if (listFiles) {
            if (selectedCount > 0) fileOut += (inv.color ? paint(src.name, fg(th.accent, true), true) : src.name) + "\n";
        } else if (countOnly) {
            std::string num = std::to_string(selectedCount);
            if (showNames) fileOut += (inv.color ? paint(src.name, fg(th.accent2, true), true) + paint(":", fg(th.muted), true) : src.name + ":");
            fileOut += (inv.color ? paint(num, fg(th.success), true) : num) + "\n";
        }
        inv.out += fileOut;
    }
    if (quiet) return 1;
    if (hadError) return 2;
    return anySelected ? 0 : 1;
}

// ---------------------------------------------------------------------------
// sort / uniq / cut / tr
// ---------------------------------------------------------------------------

int cmd_sort(Invocation& inv) {
    bool reverse = false, numeric = false, unique = false, fold = false;
    std::vector<std::string> files;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') {
            for (size_t k = 1; k < a.size(); ++k) {
                switch (a[k]) {
                case 'r': reverse = true; break;
                case 'n': numeric = true; break;
                case 'u': unique = true; break;
                case 'f': fold = true; break;
                default: err(inv, "sort: unknown option '-" + std::string(1, a[k]) + "'"); return 1;
                }
            }
            continue;
        }
        files.push_back(a);
    }
    std::string data;
    int status = 0;
    if (files.empty()) data = inv.input;
    else {
        for (const auto& f : files) {
            std::string part, error;
            if (!readFileBytes(inv.rt.resolvePath(f), part, error)) { err(inv, error); status = 1; continue; }
            data += part;
            if (!part.empty() && part.back() != '\n') data.push_back('\n');
        }
    }
    auto lines = splitLines(data);
    auto numVal = [](const std::string& s) -> double {
        const char* p = s.c_str();
        while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
        if (!*p) return 0.0;
        char* end = nullptr;
        double v = std::strtod(p, &end);
        return end == p ? 0.0 : v;
    };
    auto key = [&](const std::string& s) { return fold ? toLowerAscii(s) : s; };
    auto less = [&](const std::string& a, const std::string& b) {
        if (numeric) {
            double va = numVal(a), vb = numVal(b);
            if (va != vb) return va < vb;
        }
        return key(a) < key(b);
    };
    std::stable_sort(lines.begin(), lines.end(), less);
    if (reverse) std::reverse(lines.begin(), lines.end());
    if (unique) {
        std::vector<std::string> u;
        for (const auto& l : lines) {
            if (u.empty() || less(u.back(), l) || less(l, u.back())) u.push_back(l);
        }
        lines.swap(u);
    }
    for (const auto& l : lines) inv.out += l + "\n";
    return status;
}

int cmd_uniq(Invocation& inv) {
    bool countMode = false, duplicatesOnly = false, icase = false;
    std::vector<std::string> files;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') {
            for (size_t k = 1; k < a.size(); ++k) {
                switch (a[k]) {
                case 'c': countMode = true; break;
                case 'd': duplicatesOnly = true; break;
                case 'i': icase = true; break;
                default: err(inv, "uniq: unknown option '-" + std::string(1, a[k]) + "'"); return 1;
                }
            }
            continue;
        }
        files.push_back(a);
    }
    std::string data;
    if (files.empty()) data = inv.input;
    else if (!readInputFile(inv, files[0], data)) return 1;
    auto lines = splitLines(data);
    auto eq = [&](const std::string& a, const std::string& b) { return icase ? toLowerAscii(a) == toLowerAscii(b) : a == b; };
    std::string out;
    for (size_t i = 0; i < lines.size();) {
        size_t j = i + 1;
        while (j < lines.size() && eq(lines[i], lines[j])) ++j;
        size_t n = j - i;
        if (!(duplicatesOnly && n < 2)) {
            if (countMode) {
                std::ostringstream ss;
                ss << std::setw(7) << n << ' ';
                std::string c = ss.str();
                out += inv.color ? paint(c, fg(inv.rt.theme.muted), true) : c;
            }
            out += lines[i] + "\n";
        }
        i = j;
    }
    inv.out += out;
    return 0;
}

int cmd_cut(Invocation& inv) {
    std::string delim = "\t";
    std::string list;
    bool haveList = false, opts = true;
    std::vector<std::string> files;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && startsWith(a, "-d")) {
            if (a.size() > 2) delim = a.substr(2);
            else if (i + 1 < inv.args.size()) delim = inv.args[++i];
            else { err(inv, "option '-d' requires a delimiter"); return 1; }
            if (delim.empty()) { err(inv, "delimiter must not be empty"); return 1; }
            continue;
        }
        if (opts && startsWith(a, "-f")) {
            if (a.size() > 2) list = a.substr(2);
            else if (i + 1 < inv.args.size()) list = inv.args[++i];
            else { err(inv, "option '-f' requires a field list"); return 1; }
            haveList = true;
            continue;
        }
        if (opts && a == "-s") continue;
        if (opts && a.size() > 1 && a[0] == '-') { err(inv, "cut: unknown option '" + a + "'"); return 1; }
        files.push_back(a);
    }
    if (!haveList) { err(inv, "usage: cut -d DELIM -f LIST [FILE...]"); return 1; }
    std::vector<std::pair<long long, long long>> ranges;
    for (const auto& part : [&]() {
             std::vector<std::string> parts;
             std::string cur;
             for (char c : list) { if (c == ',') { parts.push_back(cur); cur.clear(); } else cur.push_back(c); }
             parts.push_back(cur);
             return parts;
         }()) {
        if (part.empty()) continue;
        size_t dash = part.find('-');
        long long a = 1, b = 1;
        if (dash == std::string::npos) {
            if (!parseInt(part, a) || a < 1) { err(inv, "invalid field list '" + list + "'"); return 1; }
            b = a;
        } else {
            std::string left = part.substr(0, dash), right = part.substr(dash + 1);
            if (left.empty()) a = 1;
            else if (!parseInt(left, a) || a < 1) { err(inv, "invalid field list '" + list + "'"); return 1; }
            if (right.empty()) b = 1000000000LL;
            else if (!parseInt(right, b) || b < 1) { err(inv, "invalid field list '" + list + "'"); return 1; }
            if (b < a) { err(inv, "invalid field range '" + part + "'"); return 1; }
        }
        ranges.emplace_back(a, b);
    }
    auto wanted = [&](long long idx) {
        for (const auto& r : ranges)
            if (idx >= r.first && idx <= r.second) return true;
        return false;
    };
    auto process = [&](const std::string& data) {
        for (const auto& ln : splitLines(data)) {
            std::vector<std::string> fields;
            size_t pos = 0;
            while (true) {
                size_t f = ln.find(delim, pos);
                if (f == std::string::npos) { fields.push_back(ln.substr(pos)); break; }
                fields.push_back(ln.substr(pos, f - pos));
                pos = f + delim.size();
            }
            bool first = true;
            for (size_t k = 0; k < fields.size(); ++k) {
                if (!wanted(static_cast<long long>(k + 1))) continue;
                if (!first) inv.out += delim;
                first = false;
                inv.out += fields[k];
            }
            inv.out.push_back('\n');
        }
    };
    if (files.empty()) { process(inv.input); return 0; }
    int status = 0;
    for (const auto& f : files) {
        std::string data, error;
        if (!readFileBytes(inv.rt.resolvePath(f), data, error)) { err(inv, error); status = 1; continue; }
        process(data);
    }
    return status;
}

namespace {

std::vector<int> expandCharSet(const std::string& set, bool& ok) {
    std::vector<int> out;
    ok = true;
    auto classMembers = [](const std::string& name) -> std::vector<int> {
        std::vector<int> v;
        for (int c = 0; c < 256; ++c) {
            bool add = false;
            if (name == "lower") add = std::islower(c) != 0;
            else if (name == "upper") add = std::isupper(c) != 0;
            else if (name == "digit") add = std::isdigit(c) != 0;
            else if (name == "alpha") add = std::isalpha(c) != 0;
            else if (name == "alnum") add = std::isalnum(c) != 0;
            else if (name == "space") add = std::isspace(c) != 0;
            else if (name == "punct") add = std::ispunct(c) != 0;
            else if (name == "xdigit") add = std::isxdigit(c) != 0;
            if (add) v.push_back(c);
        }
        return v;
    };
    struct Item { int ch; bool single; };
    std::vector<Item> items;
    for (size_t i = 0; i < set.size();) {
        if (set[i] == '[' && i + 1 < set.size() && set[i + 1] == ':') {
            size_t end = set.find(":]", i + 2);
            if (end == std::string::npos) { ok = false; return {}; }
            std::string name = set.substr(i + 2, end - i - 2);
            auto members = classMembers(name);
            if (members.empty() && name != "space") { ok = false; return {}; }
            for (int m : members) items.push_back({m, false});
            i = end + 2;
            continue;
        }
        int ch;
        if (set[i] == '\\' && i + 1 < set.size()) {
            ++i;
            char e = set[i++];
            switch (e) {
            case 'n': ch = '\n'; break;
            case 't': ch = '\t'; break;
            case 'r': ch = '\r'; break;
            case 'a': ch = '\a'; break;
            case 'b': ch = '\b'; break;
            case 'f': ch = '\f'; break;
            case 'v': ch = '\v'; break;
            default: ch = static_cast<unsigned char>(e); break;
            }
        } else {
            ch = static_cast<unsigned char>(set[i++]);
        }
        items.push_back({ch, true});
    }
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].single && i + 2 < items.size() && items[i + 1].single && items[i + 1].ch == '-' &&
            items[i + 2].single) {
            int lo = items[i].ch, hi = items[i + 2].ch;
            if (lo > hi) { ok = false; return {}; }
            for (int c = lo; c <= hi; ++c) out.push_back(c);
            i += 2;
        } else {
            out.push_back(items[i].ch);
        }
    }
    return out;
}

} // namespace

int cmd_tr(Invocation& inv) {
    bool del = false, squeeze = false;
    std::vector<std::string> sets;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (a.size() > 1 && a[0] == '-') {
            bool ok = true;
            for (size_t k = 1; k < a.size(); ++k) {
                if (a[k] == 'd') del = true;
                else if (a[k] == 's') squeeze = true;
                else ok = false;
            }
            if (!ok) { err(inv, "tr: unknown option '" + a + "'"); return 1; }
            continue;
        }
        sets.push_back(a);
    }
    if ((del && sets.empty()) || (!del && sets.size() < 2) || (del && sets.size() > 2)) {
        err(inv, "usage: tr [-ds] SET1 [SET2]");
        return 1;
    }
    bool ok = false;
    auto s1 = expandCharSet(sets[0], ok);
    if (!ok) { err(inv, "tr: invalid character set"); return 1; }
    std::vector<int> s2;
    if (!del) {
        s2 = expandCharSet(sets[1], ok);
        if (!ok || s2.empty()) { err(inv, "tr: invalid character set"); return 1; }
    }
    bool delMap[256] = {false};
    bool sqMap[256] = {false};
    int map[256];
    for (int c = 0; c < 256; ++c) map[c] = c;
    if (del) for (int c : s1) delMap[c & 0xFF] = true;
    else {
        for (size_t k = 0; k < s1.size(); ++k) map[s1[k] & 0xFF] = s2[std::min(k, s2.size() - 1)];
        for (int c : s2) sqMap[c & 0xFF] = true;
    }
    if (squeeze && del) for (int c : s1) sqMap[c & 0xFF] = true;
    int last = -1;
    for (unsigned char ch : inv.input) {
        int b = ch;
        if (del && delMap[b]) continue;
        int nb = del ? b : map[b];
        if (squeeze && sqMap[nb] && nb == last) continue;
        inv.out.push_back(static_cast<char>(nb));
        last = nb;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// find
// ---------------------------------------------------------------------------

int cmd_find(Invocation& inv) {
    std::vector<std::string> paths;
    size_t i = 1;
    for (; i < inv.args.size(); ++i) {
        if (inv.args[i] == "--") { ++i; break; }
        if (!inv.args[i].empty() && inv.args[i][0] == '-') break;
        paths.push_back(inv.args[i]);
    }
    if (paths.empty()) paths.push_back(".");
    std::string namePat, type;
    bool hasName = false, nameCI = false;
    int maxDepth = -1, minDepth = 0;
    for (; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        auto need = [&](const char* what) -> bool {
            if (i + 1 >= inv.args.size()) { err(inv, std::string("find: option '") + what + "' requires an argument"); return false; }
            return true;
        };
        if (a == "-name" || a == "-iname") {
            if (!need(a.c_str())) return 1;
            hasName = true;
            nameCI = a == "-iname";
            namePat = inv.args[++i];
        } else if (a == "-type") {
            if (!need("-type")) return 1;
            type = inv.args[++i];
            if (type != "f" && type != "d") { err(inv, "find: unsupported -type '" + type + "' (use f or d)"); return 1; }
        } else if (a == "-maxdepth" || a == "-mindepth") {
            if (!need(a.c_str())) return 1;
            long long v = 0;
            if (!parseInt(inv.args[++i], v) || v < 0) { err(inv, "find: invalid depth '" + inv.args[i] + "'"); return 1; }
            if (a == "-maxdepth") maxDepth = static_cast<int>(std::min<long long>(v, 100000)); else minDepth = static_cast<int>(v);
        } else if (a == "-print") {
            // default action
        } else {
            err(inv, "find: unknown option '" + a + "'");
            return 1;
        }
    }
    int status = 0;
    std::function<void(const fs::path&, const std::string&, int)> walk;
    walk = [&](const fs::path& path, const std::string& display, int depth) {
        std::error_code ec;
        fs::file_status st = fs::symlink_status(path, ec);
        if (ec || !fs::exists(st)) {
            if (depth == 0) { err(inv, "find: '" + display + "' does not exist"); status = 1; }
            return;
        }
        bool isLink = fs::is_symlink(st);
        bool isDir = fs::is_directory(st);
        bool isFile = fs::is_regular_file(st);
        if (depth >= minDepth) {
            bool ok = true;
            if (hasName) {
                std::string fn = pathUtf8(path.filename());
                if (fn.empty()) fn = display;
                if (!wildcardMatch(fn, namePat, nameCI)) ok = false;
            }
            if (ok && !type.empty()) {
                if (type == "f" && (!isFile || isLink)) ok = false;
                if (type == "d" && !isDir) ok = false;
            }
            if (ok) inv.out += display + "\n";
        }
        if (isDir && !isLink && (maxDepth < 0 || depth < maxDepth)) {
            std::vector<std::pair<std::string, fs::path>> children;
            fs::directory_iterator it(path, fs::directory_options::skip_permission_denied, ec);
            if (ec) return;
            for (const auto& entry : it) {
                std::string name = pathUtf8(entry.path().filename());
                children.emplace_back(name, entry.path());
            }
            std::sort(children.begin(), children.end(), [](const auto& a, const auto& b) {
                std::string la = toLowerAscii(a.first), lb = toLowerAscii(b.first);
                return la != lb ? la < lb : a.first < b.first;
            });
            for (const auto& ch : children) {
                std::string base = display;
                if (base.empty() || (base.back() != '/' && base.back() != '\\')) base.push_back('/');
                walk(ch.second, base + ch.first, depth + 1);
            }
        }
    };
    for (const auto& p : paths) {
        fs::path fp = u8path(inv.rt.resolvePath(p));
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(fp, ec))) {
            err(inv, "find: '" + p + "' does not exist");
            status = 1;
            continue;
        }
        walk(fp, p, 0);
    }
    return status;
}

// ---------------------------------------------------------------------------
// test / [ / true / false
// ---------------------------------------------------------------------------

namespace {

class TestParser {
public:
    TestParser(Invocation& inv, const std::vector<std::string>& toks) : inv_(inv), t_(toks) {}

    bool run(int& status) {
        if (t_.empty()) { error_ = "missing expression"; status = 2; return false; }
        auto v = parseOr();
        if (!v || pos_ != t_.size()) {
            if (error_.empty()) error_ = "unexpected operand '" + (pos_ < t_.size() ? t_[pos_] : std::string()) + "'";
            status = 2;
            return false;
        }
        status = *v ? 0 : 1;
        return true;
    }

    const std::string& error() const { return error_; }

private:
    Invocation& inv_;
    const std::vector<std::string>& t_;
    size_t pos_ = 0;
    std::string error_;

    bool atEnd() const { return pos_ >= t_.size(); }

    std::optional<bool> parseOr() {
        auto left = parseAnd();
        if (!left) return std::nullopt;
        while (!atEnd() && t_[pos_] == "-o") {
            ++pos_;
            auto right = parseAnd();
            if (!right) return std::nullopt;
            *left = *left || *right;
        }
        return left;
    }
    std::optional<bool> parseAnd() {
        auto left = parseNot();
        if (!left) return std::nullopt;
        while (!atEnd() && t_[pos_] == "-a") {
            ++pos_;
            auto right = parseNot();
            if (!right) return std::nullopt;
            *left = *left && *right;
        }
        return left;
    }
    std::optional<bool> parseNot() {
        if (!atEnd() && t_[pos_] == "!") {
            ++pos_;
            auto v = parseNot();
            if (!v) return std::nullopt;
            return !*v;
        }
        return parsePrimary();
    }
    std::optional<bool> parsePrimary() {
        if (atEnd()) { error_ = "missing operand after operator"; return std::nullopt; }
        if (t_[pos_] == "(") {
            ++pos_;
            auto v = parseOr();
            if (!v) return std::nullopt;
            if (atEnd() || t_[pos_] != ")") { error_ = "missing ')'"; return std::nullopt; }
            ++pos_;
            return v;
        }
        const std::string& a = t_[pos_];
        // Binary operators.
        if (pos_ + 2 < t_.size()) {
            const std::string& op = t_[pos_ + 1];
            if (op == "=" || op == "==" || op == "!=" || op == "-eq" || op == "-ne" || op == "-lt" || op == "-le" ||
                op == "-gt" || op == "-ge" || op == "-nt" || op == "-ot") {
                const std::string& b = t_[pos_ + 2];
                pos_ += 3;
                if (op == "=" || op == "==") return a == b;
                if (op == "!=") return a != b;
                if (op == "-nt" || op == "-ot") {
                    std::error_code e1, e2;
                    fs::path pa = u8path(inv_.rt.resolvePath(a)), pb = u8path(inv_.rt.resolvePath(b));
                    bool ea = fs::exists(pa, e1), eb = fs::exists(pb, e2);
                    auto ta = fs::last_write_time(pa, e1), tb = fs::last_write_time(pb, e2);
                    if (op == "-nt") return ea && (!eb || ta > tb);
                    return eb && (!ea || tb > ta);
                }
                long long x = 0, y = 0;
                if (!parseInt(a, x) || !parseInt(b, y)) { error_ = "integer expression expected"; return std::nullopt; }
                if (op == "-eq") return x == y;
                if (op == "-ne") return x != y;
                if (op == "-lt") return x < y;
                if (op == "-le") return x <= y;
                if (op == "-gt") return x > y;
                return x >= y;
            }
        }
        // Unary operators.
        if (pos_ + 1 < t_.size() && a.size() == 2 && a[0] == '-') {
            const std::string& arg = t_[pos_ + 1];
            char op = a[1];
            if (op == 'z' || op == 'n') { pos_ += 2; return op == 'z' ? arg.empty() : !arg.empty(); }
            if (op == 'e' || op == 'f' || op == 'd' || op == 's' || op == 'r' || op == 'w' || op == 'x' || op == 'L') {
                pos_ += 2;
                std::error_code ec;
                fs::path p = u8path(inv_.rt.resolvePath(arg));
                fs::file_status st = fs::symlink_status(p, ec);
                bool exists = !ec && fs::exists(st);
                if (op == 'L') return fs::is_symlink(st);
                if (!exists) return false;
                if (op == 'e' || op == 'r' || op == 'x') return true;
                if (op == 'w') return (GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_READONLY) == 0;
                if (op == 'd') return fs::is_directory(st);
                if (op == 's') return fs::is_regular_file(st) && fs::file_size(p, ec) > 0 && !ec;
                return fs::is_regular_file(st);
            }
        }
        ++pos_;
        return !a.empty();
    }
};

} // namespace

int cmd_test(Invocation& inv) {
    std::vector<std::string> toks(inv.args.begin() + 1, inv.args.end());
    if (inv.args[0] == "[") {
        if (toks.empty() || toks.back() != "]") {
            err(inv, "missing ']'");
            return 2;
        }
        toks.pop_back();
    }
    TestParser parser(inv, toks);
    int status = 1;
    if (!parser.run(status)) {
        err(inv, "test: " + parser.error());
        return 2;
    }
    return status;
}

int cmd_true(Invocation&) { return 0; }
int cmd_false(Invocation&) { return 1; }

// ---------------------------------------------------------------------------
// which / basename / dirname / realpath
// ---------------------------------------------------------------------------

int cmd_which(Invocation& inv) {
    if (inv.args.size() < 2) { err(inv, "usage: which COMMAND..."); return 1; }
    int status = 0;
    auto merged = inv.rt.sortedEnv(inv.envOverrides);
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& name = inv.args[i];
        if (const BuiltinDef* def = inv.rt.findBuiltin(name)) {
            inv.out += name + ": builtin (" + def->category + ")\n";
        } else if (auto it = inv.rt.aliases.find(name); it != inv.rt.aliases.end()) {
            inv.out += name + ": alias -> " + it->second + "\n";
        } else {
            std::string found = resolveExecutable(name, merged, inv.rt.cwd);
            if (found.empty()) {
                err(inv, name + " not found");
                status = 1;
            } else inv.out += found + "\n";
        }
    }
    return status;
}

int cmd_basename(Invocation& inv) {
    if (inv.args.size() < 2 || inv.args.size() > 3) { err(inv, "usage: basename PATH [SUFFIX]"); return 1; }
    std::string p = inv.args[1];
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) {
        if (p.size() == 3 && p[1] == ':') break;
        p.pop_back();
    }
    size_t slash = p.find_last_of("/\\");
    std::string base = slash == std::string::npos ? p : p.substr(slash + 1);
    if (inv.args.size() == 3 && !inv.args[2].empty() && base != inv.args[2] && endsWith(base, inv.args[2]))
        base.resize(base.size() - inv.args[2].size());
    inv.out += base + "\n";
    return 0;
}

int cmd_dirname(Invocation& inv) {
    if (inv.args.size() < 2) { err(inv, "usage: dirname PATH"); return 1; }
    std::string p = inv.args[1];
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) {
        if (p.size() == 3 && p[1] == ':') break;
        p.pop_back();
    }
    size_t slash = p.find_last_of("/\\");
    std::string dir;
    if (slash == std::string::npos) dir = ".";
    else if (slash == 0) dir = p.substr(0, 1);
    else {
        dir = p.substr(0, slash);
        if (dir.size() == 2 && dir[1] == ':') dir += p[slash];
    }
    inv.out += dir + "\n";
    return 0;
}

int cmd_realpath(Invocation& inv) {
    if (inv.args.size() < 2) { err(inv, "usage: realpath PATH..."); return 1; }
    int status = 0;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        std::error_code ec;
        fs::path p = fs::canonical(u8path(inv.rt.resolvePath(inv.args[i])), ec);
        if (ec) { err(inv, "realpath: '" + inv.args[i] + "' does not exist"); status = 1; continue; }
        inv.out += preferredPath(pathUtf8(p)) + "\n";
    }
    return status;
}

} // namespace ocl::bi
