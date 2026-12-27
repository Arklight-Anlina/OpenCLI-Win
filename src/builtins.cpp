#include "builtins_impl.hpp"

#include "jsonfmt.hpp"
#include "markdown.hpp"
#include "pathutil.hpp"
#include "process.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <set>
#include <sstream>
#include <system_error>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ocl::bi {

namespace fs = std::filesystem;

void err(Invocation& inv, std::string_view message) {
    inv.err += inv.rt.errorText(message);
}

void line(Invocation& inv, std::string_view text) {
    inv.out.append(text);
    inv.out.push_back('\n');
}

bool parseInt(std::string_view s, long long& out) {
    std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long long v = std::strtoll(t.c_str(), &end, 10);
    if (errno != 0 || end == t.c_str() || *end != '\0') return false;
    out = v;
    return true;
}

std::string quoteDisplay(std::string_view s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

// ---------------------------------------------------------------------------
// Shell & configuration builtins
// ---------------------------------------------------------------------------

int cmd_alias(Invocation& inv) {
    if (inv.args.size() == 1) {
        std::vector<std::pair<std::string, std::string>> items(inv.rt.aliases.begin(), inv.rt.aliases.end());
        std::sort(items.begin(), items.end());
        for (const auto& kv : items) {
            std::string l = "alias " + kv.first + "=" + quoteDisplay(kv.second);
            line(inv, l);
        }
        return 0;
    }
    int status = 0;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        size_t eq = a.find('=');
        if (eq == std::string::npos) {
            auto it = inv.rt.aliases.find(a);
            if (it == inv.rt.aliases.end()) { err(inv, "alias: " + a + ": not found"); status = 1; }
            else line(inv, "alias " + a + "=" + quoteDisplay(it->second));
            continue;
        }
        std::string name = a.substr(0, eq), value = a.substr(eq + 1);
        bool valid = !name.empty() && (std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_');
        for (char c : name)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) valid = false;
        if (!valid) { err(inv, "alias: invalid name '" + name + "'"); status = 1; continue; }
        if (value.empty()) { inv.rt.aliases.erase(name); continue; }
        inv.rt.aliases[name] = value;
    }
    return status;
}

int cmd_unalias(Invocation& inv) {
    if (inv.args.size() < 2) { err(inv, "usage: unalias NAME... | unalias -a"); return 1; }
    int status = 0;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        if (inv.args[i] == "-a") { inv.rt.aliases.clear(); continue; }
        if (inv.rt.aliases.erase(inv.args[i]) == 0) { err(inv, "unalias: " + inv.args[i] + ": not found"); status = 1; }
    }
    return status;
}

namespace {
bool validVarName(std::string_view s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}
} // namespace

int cmd_set(Invocation& inv) {
    if (inv.args.size() == 1) {
        for (const auto& kv : inv.rt.sortedVars()) line(inv, kv.first + "=" + kv.second);
        return 0;
    }
    int status = 0;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        size_t eq = a.find('=');
        if (eq == std::string::npos) {
            err(inv, "set: expected NAME=VALUE, got '" + a + "'");
            status = 1;
            continue;
        }
        std::string name = a.substr(0, eq), value = a.substr(eq + 1);
        if (!validVarName(name)) { err(inv, "set: invalid variable name '" + name + "'"); status = 1; continue; }
        inv.rt.setVar(name, value);
    }
    return status;
}

int cmd_unset(Invocation& inv) {
    if (inv.args.size() < 2) { err(inv, "usage: unset NAME..."); return 1; }
    for (size_t i = 1; i < inv.args.size(); ++i) inv.rt.unsetVar(inv.args[i]);
    return 0;
}

int cmd_export(Invocation& inv) {
    bool list = inv.args.size() == 1 || (inv.args.size() == 2 && inv.args[1] == "-p");
    if (list) {
        for (const auto& kv : inv.rt.sortedEnv()) {
            std::string prefix = inv.color ? paint("export ", fg(inv.rt.theme.keyword, true), true) : "export ";
            std::string key = inv.color ? paint(kv.first, fg(inv.rt.theme.key), true) : kv.first;
            inv.out += prefix + key + "=" + kv.second + "\n";
        }
        return 0;
    }
    int status = 0;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (a == "-p") continue;
        size_t eq = a.find('=');
        std::string name = eq == std::string::npos ? a : a.substr(0, eq);
        if (!validVarName(name)) { err(inv, "export: invalid variable name '" + name + "'"); status = 1; continue; }
        std::string value;
        if (eq != std::string::npos) value = a.substr(eq + 1);
        else if (auto it = inv.rt.vars.find(name); it != inv.rt.vars.end()) value = it->second;
        else value = inv.rt.getEnv(name);
        inv.rt.exportVar(name, value);
    }
    return status;
}

int cmd_env(Invocation& inv) {
    if (inv.args.size() > 1) {
        err(inv, "env: listing only; run external commands directly or use NAME=value COMMAND");
        return 1;
    }
    for (const auto& kv : inv.rt.sortedEnv(inv.envOverrides)) {
        if (inv.color) {
            std::string key = paint(kv.first, fg(inv.rt.theme.key, true), true);
            std::string eq = paint("=", fg(inv.rt.theme.muted), true);
            inv.out += key + eq + kv.second + "\n";
        } else {
            inv.out += kv.first + "=" + kv.second + "\n";
        }
    }
    return 0;
}

int cmd_exit(Invocation& inv) {
    int code = inv.rt.lastStatus;
    if (inv.args.size() >= 2) {
        long long v = 0;
        if (!parseInt(inv.args[1], v) || v < 0 || v > 255) {
            err(inv, "exit: numeric argument between 0 and 255 required");
            return 2;
        }
        code = static_cast<int>(v);
    }
    inv.rt.exitRequested = true;
    inv.rt.exitCode = code;
    return code;
}

int cmd_break(Invocation& inv) {
    if (inv.rt.loopDepth <= 0) { err(inv, "break: only meaningful inside a for loop"); return 1; }
    inv.rt.control = FlowControl::Break;
    return 0;
}

int cmd_continue(Invocation& inv) {
    if (inv.rt.loopDepth <= 0) { err(inv, "continue: only meaningful inside a for loop"); return 1; }
    inv.rt.control = FlowControl::Continue;
    return 0;
}

int cmd_history(Invocation& inv) {
    if (inv.args.size() >= 2 && (inv.args[1] == "-c" || inv.args[1] == "--clear")) {
        inv.rt.clearHistory();
        return 0;
    }
    size_t start = 0;
    if (inv.args.size() >= 2) {
        long long n = 0;
        if (!parseInt(inv.args[1], n) || n < 0) { err(inv, "history: invalid count '" + inv.args[1] + "'"); return 1; }
        if (static_cast<size_t>(n) < inv.rt.history.size()) start = inv.rt.history.size() - static_cast<size_t>(n);
    }
    int width = static_cast<int>(std::to_string(inv.rt.history.size()).size());
    for (size_t i = start; i < inv.rt.history.size(); ++i) {
        std::string num = std::to_string(i + 1);
        num.insert(0, static_cast<size_t>(std::max(0, width - static_cast<int>(num.size()))), ' ');
        if (inv.color) inv.out += paint(num, fg(inv.rt.theme.muted), true) + "  ";
        else inv.out += num + "  ";
        inv.out += inv.rt.history[i] + "\n";
    }
    return 0;
}

int cmd_theme(Invocation& inv) {
    if (inv.args.size() < 2) {
        inv.out += "Current theme: " + inv.rt.theme.name + "\n";
        inv.out += "Available themes: " + themeNames() + "\n";
        return 0;
    }
    const std::string& name = inv.args[1];
    if (!themeExists(name)) {
        err(inv, "theme: unknown theme '" + name + "' (available: " + themeNames() + ")");
        return 1;
    }
    inv.rt.theme = themeByName(name);
    inv.out += "Theme set to " + inv.rt.theme.name + "\n";
    return 0;
}

int cmd_clear(Invocation& inv) {
    if (inv.color) inv.out += "\x1b[2J\x1b[3J\x1b[H";
    return 0;
}

int cmd_version(Invocation& inv) {
    Theme& th = inv.rt.theme;
    std::string name = inv.color ? paint("OpenCLI", fg(th.accent, true), true) : "OpenCLI";
    std::string ver = inv.color ? paint("v" OPENCLI_VERSION_STRING, fg(th.success), true) : "v" OPENCLI_VERSION_STRING;
    inv.out += name + " " + ver + "\n";
    inv.out += "Runtime: opencli_core.dll | Theme: " + th.name + " | Width: " + std::to_string(inv.rt.width) + "\n";
    return 0;
}

int cmd_help(Invocation& inv) {
    Theme& th = inv.rt.theme;
    bool c = inv.color;
    auto namePaint = [&](std::string_view s) { return c ? paint(s, fg(th.accent, true), true) : std::string(s); };
    if (inv.args.size() >= 2) {
        const BuiltinDef* def = inv.rt.findBuiltin(inv.args[1]);
        if (!def) {
            err(inv, "help: no builtin named '" + inv.args[1] + "' (slash actions such as /" + inv.args[1] + " map to the same builtins)");
            return 1;
        }
        inv.out += namePaint(def->name) + "  [" + def->category + "]\n";
        inv.out += "  " + std::string(def->summary) + "\n";
        inv.out += "  Usage: " + std::string(def->usage) + "\n";
        if (std::string(def->name) == "md") {
            inv.out += "  Renders Markdown (headings, emphasis, lists, task lists, quotes, fenced code with highlighting,\n";
            inv.out += "  tables, links, rules) as coloured ANSI text. Options: md [--width N] [FILE...]\n";
        }
        return 0;
    }
    inv.out += namePaint("OpenCLI Flow Shell") + " — a developer terminal for Windows 10+\n\n";
    inv.out += "Flow syntax:\n";
    inv.out += "  " + namePaint("A |> B") + "            flow pipe (same as A | B);  >  >>  <  2>  &>  redirect\n";
    inv.out += "  " + namePaint("let $x = A | B") + "   capture pipeline output; also: A | B => $x\n";
    inv.out += "  " + namePaint("when C { ... } else { ... }") + "   branch on exit status (0 = true)\n";
    inv.out += "  " + namePaint("for $f in *.md { /md $f }") + "   loop over expanded words/globs\n";
    inv.out += "  " + namePaint("for $l in [ls | sort] { ... }") + " loop over pipeline lines\n";
    inv.out += "  " + namePaint("/md") + "  " + namePaint("/json") + "  " + namePaint("/ls") + " ...        native slash actions; all builtins are available as /name\n";
    inv.out += "  Variables: $NAME ${NAME} $1..$9 $# $? $0; command substitution: $(pipeline); quotes: 'raw' \"expanded\"\n";
    inv.out += "  Comments start with #.  External programs are resolved through PATH and PATHEXT.\n\n";
    inv.out += "Builtins (" + std::to_string(builtinRegistry().size()) + "):\n";
    static const char* cats[] = {"shell", "files", "text", "ui", "logic"};
    for (const char* cat : cats) {
        std::string row;
        for (const auto& def : builtinRegistry()) {
            if (std::string(def.category) != cat) continue;
            if (!row.empty()) row += "  ";
            row += namePaint(def.name);
        }
        if (row.empty()) continue;
        std::string header = std::string(cat) + ": ";
        inv.out += "  " + (c ? paint(header, fg(th.muted, true), true) : header) + " " + row + "\n";
    }
    inv.out += "\nType 'help NAME' for usage, e.g. help md, help grep, help find.\n";
    return 0;
}

// ---------------------------------------------------------------------------
// Filesystem metadata helpers
// ---------------------------------------------------------------------------

namespace {

struct FileMeta {
    bool ok = false;
    DWORD attrs = 0;
    unsigned long long size = 0;
    FILETIME mtime{};
    std::string mtimeText;
    std::string typeName;
};

std::string fileTimeText(const FILETIME& ft) {
    FILETIME local{};
    SYSTEMTIME st{};
    FileTimeToLocalFileTime(&ft, &local);
    FileTimeToSystemTime(&local, &st);
    char buf[64];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

FileMeta loadMeta(const std::string& absPath) {
    FileMeta m;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    std::wstring w = toWide(absPath);
    if (!GetFileAttributesExW(w.c_str(), GetFileExInfoStandard, &data)) return m;
    m.ok = true;
    m.attrs = data.dwFileAttributes;
    m.size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    m.mtime = data.ftLastWriteTime;
    m.mtimeText = fileTimeText(m.mtime);
    bool isDir = (m.attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    bool isLink = (m.attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(u8path(absPath), ec))) isLink = true;
    m.typeName = isLink ? "symbolic link" : (isDir ? "directory" : "regular file");
    if (isLink) {
        // Report the link's own attributes for size, but keep the link type.
        m.attrs &= ~FILE_ATTRIBUTE_DIRECTORY;
    } else if (isDir) m.size = 0;
    return m;
}

bool isExecutableName(std::string_view name) {
    std::string low = toLowerAscii(name);
    size_t dot = low.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = low.substr(dot);
    return ext == ".exe" || ext == ".bat" || ext == ".cmd" || ext == ".com" || ext == ".ps1";
}

std::string modeString(const FileMeta& m) {
    bool dir = (m.attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    bool link = m.typeName == "symbolic link";
    bool ro = (m.attrs & FILE_ATTRIBUTE_READONLY) != 0;
    std::string s;
    s.push_back(link ? 'l' : (dir ? 'd' : '-'));
    s += ro ? "r--r--r--" : (dir ? "rwxr-xr-x" : "rw-r--r--");
    return s;
}

bool isHiddenFile(const std::string& name, DWORD attrs) {
    return (!name.empty() && name[0] == '.') || (attrs & FILE_ATTRIBUTE_HIDDEN) != 0;
}

} // namespace

// ---------------------------------------------------------------------------
// pwd / cd
// ---------------------------------------------------------------------------

int cmd_pwd(Invocation& inv) {
    inv.out += inv.rt.cwd + "\n";
    return 0;
}

int cmd_cd(Invocation& inv) {
    if (inv.args.size() > 2) { err(inv, "usage: cd [PATH]"); return 1; }
    std::string target;
    if (inv.args.size() == 1) target = homeDirectory();
    else if (inv.args[1] == "-") {
        target = inv.rt.getVar("OLDPWD");
        if (target.empty()) { err(inv, "cd: OLDPWD is not set"); return 1; }
        inv.out += target + "\n";
    } else target = inv.args[1];
    std::string error;
    if (!inv.rt.changeDirectory(target, error)) { err(inv, "cd: " + error); return 1; }
    return 0;
}

// ---------------------------------------------------------------------------
// ls
// ---------------------------------------------------------------------------

int cmd_ls(Invocation& inv) {
    bool all = false, longFmt = false, human = false, reverse = false, recursive = false, classify = false;
    bool one = false, dirOnly = false;
    std::vector<std::string> paths;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') {
            for (size_t k = 1; k < a.size(); ++k) {
                switch (a[k]) {
                case 'a': all = true; break;
                case 'l': longFmt = true; break;
                case 'h': human = true; break;
                case 'r': reverse = true; break;
                case 'R': recursive = true; break;
                case 'F': classify = true; break;
                case '1': one = true; break;
                case 'd': dirOnly = true; break;
                default: err(inv, std::string("ls: unknown option '-") + a[k] + "'"); return 2;
                }
            }
            continue;
        }
        paths.push_back(a);
    }
    if (paths.empty()) paths.push_back(".");
    Theme& th = inv.rt.theme;
    bool c = inv.color;
    struct Entry {
        std::string name;
        std::string abs;
        FileMeta meta;
        std::string colored;
        std::string plain;
        int width = 0;
    };
    int status = 0;
    int printedBlocks = 0;

    auto styleEntry = [&](const std::string& name, const FileMeta& m, bool withSuffix) -> std::pair<std::string, std::string> {
        std::string suffix;
        if (withSuffix) {
            if ((m.attrs & FILE_ATTRIBUTE_DIRECTORY) && m.typeName != "symbolic link") suffix = "/";
            else if (m.typeName == "symbolic link") suffix = "@";
            else if (isExecutableName(name)) suffix = "*";
        }
        std::string plain = name + suffix;
        if (!c) return {plain, plain};
        Style st;
        if ((m.attrs & FILE_ATTRIBUTE_DIRECTORY) && m.typeName != "symbolic link") st = fg(th.accent, true);
        else if (m.typeName == "symbolic link") st = fg(th.accent2, true);
        else if (isExecutableName(name)) st = fg(th.success, true);
        return {paint(plain, st, true), plain};
    };

    std::function<void(const std::string&, const std::string&, bool)> listDir;
    listDir = [&](const std::string& absDir, const std::string& display, bool showHeader) {
        if (printedBlocks++ > 0) inv.out += "\n";
        if (showHeader) {
            std::string h = display + ":";
            inv.out += (c ? paint(h, fg(th.accent2, true), true) : h) + "\n";
        }
        std::vector<Entry> entries;
        if (all) {
            for (const char* dot : {".", ".."}) {
                Entry e;
                e.name = dot;
                e.abs = absDir;
                e.meta = loadMeta(absDir);
                e.meta.typeName = "directory";
                e.meta.attrs |= FILE_ATTRIBUTE_DIRECTORY;
                auto p = styleEntry(dot, e.meta, classify);
                e.colored = p.first; e.plain = p.second; e.width = displayWidth(e.plain);
                entries.push_back(std::move(e));
            }
        }
        std::error_code ec;
        fs::directory_iterator it(u8path(absDir), fs::directory_options::skip_permission_denied, ec);
        if (ec) {
            err(inv, "ls: cannot open directory '" + display + "': " + ec.message());
            status = 2;
            return;
        }
        for (const auto& de : it) {
            std::string name = pathUtf8(de.path().filename());
            std::string full = pathUtf8((u8path(absDir) / de.path().filename()).lexically_normal());
            FileMeta m = loadMeta(full);
            if (!m.ok) continue;
            if (!all && isHiddenFile(name, m.attrs)) continue;
            Entry e;
            e.name = name;
            e.abs = full;
            e.meta = m;
            auto p = styleEntry(name, m, classify);
            e.colored = p.first; e.plain = p.second; e.width = displayWidth(e.plain);
            entries.push_back(std::move(e));
        }
        std::sort(entries.begin(), entries.end(), [&](const Entry& a, const Entry& b) {
            std::string la = toLowerAscii(a.name), lb = toLowerAscii(b.name);
            if (la != lb) return reverse ? la > lb : la < lb;
            return reverse ? a.name > b.name : a.name < b.name;
        });
        if (longFmt) {
            for (const auto& e : entries) {
                std::string size = formatSize(e.meta.size, human);
                if (size.size() < 10) size.insert(0, 10 - size.size(), ' ');
                std::string mode = modeString(e.meta);
                std::string mstr = c ? paint(mode, fg(th.muted), true) + " " + paint(size, fg(th.numberLit), true) + " " +
                                          paint(e.meta.mtimeText, fg(th.muted), true) + " "
                                    : mode + " " + size + " " + e.meta.mtimeText + " ";
                inv.out += mstr + e.colored + "\n";
            }
        } else if (entries.empty()) {
            // nothing
        } else {
            int maxW = 0;
            for (const auto& e : entries) maxW = std::max(maxW, e.width);
            int usable = std::max(20, inv.rt.width);
            int ncols = one ? 1 : std::max(1, usable / (maxW + 2));
            ncols = std::min(ncols, static_cast<int>(entries.size()));
            int rows = (static_cast<int>(entries.size()) + ncols - 1) / ncols;
            for (int r = 0; r < rows; ++r) {
                std::string outLine;
                for (int col = 0; col < ncols; ++col) {
                    size_t idx = static_cast<size_t>(col * rows + r);
                    if (idx >= entries.size()) continue;
                    bool lastInRow = true;
                    for (int c2 = col + 1; c2 < ncols; ++c2) {
                        if (static_cast<size_t>(c2 * rows + r) < entries.size()) { lastInRow = false; break; }
                    }
                    outLine += entries[idx].colored;
                    if (!lastInRow) outLine.append(static_cast<size_t>(maxW - entries[idx].width + 2), ' ');
                }
                inv.out += outLine + "\n";
            }
        }
        if (recursive) {
            for (const auto& e : entries) {
                if (e.name == "." || e.name == "..") continue;
                if (!(e.meta.attrs & FILE_ATTRIBUTE_DIRECTORY) || e.meta.typeName == "symbolic link") continue;
                std::string childDisplay = display;
                if (childDisplay == ".") childDisplay = "./" + e.name;
                else if (childDisplay == "..") childDisplay = "../" + e.name;
                else if (!childDisplay.empty() && (childDisplay.back() == '/' || childDisplay.back() == '\\')) childDisplay += e.name;
                else childDisplay += "/" + e.name;
                listDir(e.abs, childDisplay, true);
            }
        }
    };

    for (const auto& rawPath : paths) {
        std::string abs = inv.rt.resolvePath(rawPath);
        FileMeta m = loadMeta(abs);
        if (!m.ok) {
            err(inv, "ls: cannot access '" + rawPath + "': No such file or directory");
            status = 2;
            continue;
        }
        bool isDir = (m.attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (!isDir || dirOnly) {
            Entry e;
            e.name = rawPath;
            e.meta = m;
            auto p = styleEntry(rawPath, m, classify);
            e.colored = p.first; e.plain = p.second;
            if (longFmt) {
                std::string size = formatSize(m.size, human);
                if (size.size() < 10) size.insert(0, 10 - size.size(), ' ');
                std::string mode = modeString(m);
                inv.out += (c ? paint(mode, fg(th.muted), true) + " " + paint(size, fg(th.numberLit), true) + " " +
                                   paint(m.mtimeText, fg(th.muted), true) + " "
                             : mode + " " + size + " " + m.mtimeText + " ") + e.colored + "\n";
            } else inv.out += e.colored + "\n";
            ++printedBlocks;
            continue;
        }
        bool showHeader = paths.size() > 1 || recursive;
        listDir(abs, rawPath, showHeader);
    }
    return status;
}

// ---------------------------------------------------------------------------
// tree
// ---------------------------------------------------------------------------

int cmd_tree(Invocation& inv) {
    bool all = false;
    int maxDepth = -1;
    std::string root = ".";
    std::vector<std::string> pos;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (a == "-a") { all = true; continue; }
        if (a == "-L") {
            if (i + 1 >= inv.args.size()) { err(inv, "tree: -L requires a depth"); return 1; }
            long long v = 0;
            if (!parseInt(inv.args[++i], v) || v < 0) { err(inv, "tree: invalid depth"); return 1; }
            maxDepth = static_cast<int>(v);
            continue;
        }
        if (a == "--") { for (++i; i < inv.args.size(); ++i) pos.push_back(inv.args[i]); break; }
        if (startsWith(a, "-L") && a.size() > 2) {
            long long v = 0;
            if (!parseInt(a.substr(2), v) || v < 0) { err(inv, "tree: invalid depth"); return 1; }
            maxDepth = static_cast<int>(v);
            continue;
        }
        if (a.size() > 1 && a[0] == '-') { err(inv, "tree: unknown option '" + a + "'"); return 1; }
        pos.push_back(a);
    }
    if (pos.size() > 1) { err(inv, "usage: tree [-a] [-L DEPTH] [PATH]"); return 1; }
    if (!pos.empty()) root = pos[0];
    std::string absRoot = inv.rt.resolvePath(root);
    std::error_code ec;
    fs::file_status rs = fs::symlink_status(u8path(absRoot), ec);
    if (ec || !fs::exists(rs) || !fs::is_directory(rs)) {
        err(inv, "tree: '" + root + "' is not a directory");
        return 1;
    }
    Theme& th = inv.rt.theme;
    bool c = inv.color;
    int dirs = 0, files = 0;
    std::string out;
    auto rootLabel = root;
    out += (c ? paint(rootLabel, fg(th.accent, true), true) : rootLabel) + "\n";
    std::function<void(const fs::path&, const std::string&, int)> walk;
    walk = [&](const fs::path& dir, const std::string& prefix, int depth) {
        if (maxDepth >= 0 && depth >= maxDepth) return;
        struct Child { std::string name; fs::path path; bool isDir; };
        std::vector<Child> children;
        std::error_code e;
        fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, e);
        if (e) return;
        for (const auto& de : it) {
            std::string name = pathUtf8(de.path().filename());
            std::error_code e2;
            fs::file_status st = fs::symlink_status(de.path(), e2);
            if (e2) continue;
            DWORD attrs = GetFileAttributesW(de.path().c_str());
            if (!all && isHiddenFile(name, attrs == INVALID_FILE_ATTRIBUTES ? 0 : attrs)) continue;
            bool isLink = fs::is_symlink(st);
            bool isDir = fs::is_directory(st) && !isLink;
            children.push_back({name, de.path(), isDir});
        }
        std::sort(children.begin(), children.end(), [](const Child& a, const Child& b) {
            std::string la = toLowerAscii(a.name), lb = toLowerAscii(b.name);
            return la != lb ? la < lb : a.name < b.name;
        });
        for (size_t k = 0; k < children.size(); ++k) {
            bool last = k + 1 == children.size();
            const auto& ch = children[k];
            out += prefix + (last ? "└── " : "├── ");
            std::error_code e2;
            bool link = fs::is_symlink(fs::symlink_status(ch.path, e2));
            if (ch.isDir) {
                ++dirs;
                out += (c ? paint(ch.name + "/", fg(th.accent, true), true) : ch.name + "/") + "\n";
                walk(ch.path, prefix + (last ? "    " : "│   "), depth + 1);
            } else {
                ++files;
                std::string suffix = link ? "@" : (isExecutableName(ch.name) ? "*" : "");
                Style st = link ? fg(th.accent2, true) : (isExecutableName(ch.name) ? fg(th.success, true) : fg(th.muted));
                out += (c ? paint(ch.name + suffix, st, true) : ch.name + suffix) + "\n";
            }
        }
    };
    walk(u8path(absRoot), "", 0);
    out += "\n" + std::to_string(dirs) + " director" + (dirs == 1 ? "y" : "ies") + ", " + std::to_string(files) + " file" +
           (files == 1 ? "" : "s") + "\n";
    inv.out += out;
    return 0;
}

// ---------------------------------------------------------------------------
// mkdir / rmdir / rm / cp / mv / touch / stat
// ---------------------------------------------------------------------------

int cmd_mkdir(Invocation& inv) {
    bool parents = false;
    std::vector<std::string> dirs;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && (a == "-p" || a == "--parents")) { parents = true; continue; }
        if (opts && a.size() > 1 && a[0] == '-') {
            bool ok = true;
            for (size_t k = 1; k < a.size(); ++k) if (a[k] != 'p') ok = false;
            if (!ok) { err(inv, "mkdir: unknown option '" + a + "'"); return 1; }
            parents = true;
            continue;
        }
        dirs.push_back(a);
    }
    if (dirs.empty()) { err(inv, "usage: mkdir [-p] DIRECTORY..."); return 1; }
    int status = 0;
    for (const auto& d : dirs) {
        fs::path p = u8path(inv.rt.resolvePath(d));
        std::error_code ec;
        if (parents) {
            if (fs::exists(p, ec)) {
                if (!fs::is_directory(p, ec)) { err(inv, "mkdir: cannot create directory '" + d + "': File exists"); status = 1; }
                continue;
            }
            if (!fs::create_directories(p, ec) && ec) { err(inv, "mkdir: cannot create directory '" + d + "': " + ec.message()); status = 1; }
        } else {
            if (fs::exists(p, ec)) { err(inv, "mkdir: cannot create directory '" + d + "': File exists"); status = 1; continue; }
            if (!fs::create_directory(p, ec) || ec) { err(inv, "mkdir: cannot create directory '" + d + "': " + (ec ? ec.message() : "failed")); status = 1; }
        }
    }
    return status;
}

int cmd_rmdir(Invocation& inv) {
    std::vector<std::string> dirs;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') { err(inv, "rmdir: unknown option '" + a + "'"); return 1; }
        dirs.push_back(a);
    }
    if (dirs.empty()) { err(inv, "usage: rmdir DIRECTORY..."); return 1; }
    int status = 0;
    for (const auto& d : dirs) {
        fs::path p = u8path(inv.rt.resolvePath(d));
        std::error_code ec;
        fs::file_status st = fs::symlink_status(p, ec);
        if (ec || !fs::exists(st)) { err(inv, "rmdir: failed to remove '" + d + "': No such file or directory"); status = 1; continue; }
        if (!fs::is_directory(st)) { err(inv, "rmdir: failed to remove '" + d + "': Not a directory"); status = 1; continue; }
        if (!fs::remove(p, ec) || ec) { err(inv, "rmdir: failed to remove '" + d + "': Directory not empty or access denied"); status = 1; }
    }
    return status;
}

int cmd_rm(Invocation& inv) {
    bool rec = false, force = false;
    std::vector<std::string> paths;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') {
            bool ok = true;
            for (size_t k = 1; k < a.size(); ++k) {
                if (a[k] == 'r' || a[k] == 'R') rec = true;
                else if (a[k] == 'f') force = true;
                else if (a[k] == 'i') { /* accepted, non-interactive tool: behaves as without -f */ }
                else ok = false;
            }
            if (!ok) { err(inv, "rm: unknown option '" + a + "'"); return 1; }
            continue;
        }
        paths.push_back(a);
    }
    if (paths.empty()) {
        if (force) return 0;
        err(inv, "usage: rm [-rf] FILE...");
        return 1;
    }
    int status = 0;
    for (const auto& raw : paths) {
        fs::path p = u8path(inv.rt.resolvePath(raw));
        std::error_code ec;
        fs::file_status st = fs::symlink_status(p, ec);
        if (ec || !fs::exists(st)) {
            if (!force) { err(inv, "rm: cannot remove '" + raw + "': No such file or directory"); status = 1; }
            continue;
        }
        std::string leaf = raw;
        while (leaf.size() > 1 && (leaf.back() == '/' || leaf.back() == '\\')) leaf.pop_back();
        std::string fn = pathUtf8(p.filename());
        bool isRoot = p.parent_path() == p || p == p.root_path();
        bool isCwd = toLowerAscii(preferredPath(pathUtf8(p.lexically_normal()))) == toLowerAscii(preferredPath(inv.rt.cwd));
        if (fn == "." || fn == ".." || isRoot || isCwd || raw == "." || raw == ".." || leaf == "." || leaf == "..") {
            err(inv, "rm: refusing to remove '" + raw + "' (protected path)");
            status = 1;
            continue;
        }
        if (fs::is_directory(st)) {
            if (!rec) { err(inv, "rm: cannot remove '" + raw + "': Is a directory (use -r)"); status = 1; continue; }
            std::error_code rec_ec;
            fs::remove_all(p, rec_ec);
            if (rec_ec) { err(inv, "rm: cannot remove '" + raw + "': " + rec_ec.message()); status = 1; }
        } else {
            if (!fs::remove(p, ec) || ec) {
                if (!force) { err(inv, "rm: cannot remove '" + raw + "': " + (ec ? ec.message() : "failed")); status = 1; }
            }
        }
    }
    return status;
}

namespace {

/* Recursively copy src into dst, merging with existing directories. */
bool copyTree(const fs::path& src, const fs::path& dst, bool recursive, std::error_code& ec) {
    fs::file_status st = fs::symlink_status(src, ec);
    if (ec) return false;
    if (fs::is_directory(st)) {
        if (!recursive) {
            ec = std::make_error_code(std::errc::is_a_directory);
            return false;
        }
        fs::create_directories(dst, ec);
        if (ec) return false;
        fs::directory_iterator it(src, fs::directory_options::skip_permission_denied, ec);
        if (ec) return false;
        for (const auto& de : it) {
            if (!copyTree(de.path(), dst / de.path().filename(), true, ec)) return false;
        }
        return true;
    }
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

bool pathIsInside(const fs::path& child, const fs::path& parent) {
    std::string c = toLowerAscii(preferredPath(pathUtf8(child.lexically_normal())));
    std::string p = toLowerAscii(preferredPath(pathUtf8(parent.lexically_normal())));
    if (c == p) return true;
    if (p.empty()) return false;
    if (p.back() != '\\') p.push_back('\\');
    return startsWith(c, p);
}

} // namespace

int cmd_cp(Invocation& inv) {
    bool rec = false;
    std::vector<std::string> pos;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') {
            bool ok = true;
            for (size_t k = 1; k < a.size(); ++k) {
                if (a[k] == 'r' || a[k] == 'R') rec = true;
                else ok = false;
            }
            if (!ok) { err(inv, "cp: unknown option '" + a + "'"); return 1; }
            continue;
        }
        pos.push_back(a);
    }
    if (pos.size() < 2) { err(inv, "usage: cp [-r] SOURCE... DEST"); return 1; }
    std::string destRaw = pos.back();
    pos.pop_back();
    fs::path dest = u8path(inv.rt.resolvePath(destRaw));
    std::error_code ec;
    bool destIsDir = fs::is_directory(dest, ec);
    if (pos.size() > 1 && !destIsDir) { err(inv, "cp: target '" + destRaw + "' is not a directory"); return 1; }
    int status = 0;
    for (const auto& srcRaw : pos) {
        fs::path src = u8path(inv.rt.resolvePath(srcRaw));
        std::error_code e;
        fs::file_status st = fs::symlink_status(src, e);
        if (e || !fs::exists(st)) { err(inv, "cp: cannot stat '" + srcRaw + "': No such file or directory"); status = 1; continue; }
        fs::path target = destIsDir ? (dest / src.filename()) : dest;
        if (fs::is_directory(st)) {
            if (!rec) { err(inv, "cp: -r not specified; omitting directory '" + srcRaw + "'"); status = 1; continue; }
            if (pathIsInside(target, src)) {
                err(inv, "cp: cannot copy a directory, '" + srcRaw + "', into itself");
                status = 1;
                continue;
            }
            std::error_code ce;
            if (!copyTree(src, target, true, ce))
                { err(inv, "cp: cannot copy '" + srcRaw + "' to '" + destRaw + "': " + ce.message()); status = 1; }
        } else {
            std::error_code ce;
            if (fs::is_directory(target, ce)) {
                err(inv, "cp: cannot overwrite directory '" + destRaw + "' with non-directory");
                status = 1;
                continue;
            }
            fs::copy_file(src, target, fs::copy_options::overwrite_existing, ce);
            if (ce) err(inv, "cp: cannot copy '" + srcRaw + "' to '" + destRaw + "': " + ce.message());
            if (ce) status = 1;
        }
    }
    return status;
}

int cmd_mv(Invocation& inv) {
    std::vector<std::string> pos;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && a.size() > 1 && a[0] == '-') { err(inv, "mv: unknown option '" + a + "'"); return 1; }
        pos.push_back(a);
    }
    if (pos.size() < 2) { err(inv, "usage: mv SOURCE... DEST"); return 1; }
    std::string destRaw = pos.back();
    pos.pop_back();
    fs::path dest = u8path(inv.rt.resolvePath(destRaw));
    std::error_code ec;
    bool destIsDir = fs::is_directory(dest, ec);
    if (pos.size() > 1 && !destIsDir) { err(inv, "mv: target '" + destRaw + "' is not a directory"); return 1; }
    int status = 0;
    for (const auto& srcRaw : pos) {
        fs::path src = u8path(inv.rt.resolvePath(srcRaw));
        std::error_code e;
        fs::file_status st = fs::symlink_status(src, e);
        if (e || !fs::exists(st)) { err(inv, "mv: cannot stat '" + srcRaw + "': No such file or directory"); status = 1; continue; }
        fs::path target = destIsDir ? (dest / src.filename()) : dest;
        if (toLowerAscii(preferredPath(pathUtf8(src.lexically_normal()))) ==
            toLowerAscii(preferredPath(pathUtf8(target.lexically_normal())))) {
            err(inv, "mv: '" + srcRaw + "' and '" + destRaw + "' are the same file");
            status = 1;
            continue;
        }
        bool srcDir = fs::is_directory(st);
        if (srcDir && pathIsInside(target, src)) { err(inv, "mv: cannot move '" + srcRaw + "' into itself"); status = 1; continue; }
        std::error_code re;
        fs::rename(src, target, re);
        if (re) {
            // Cross-volume fallback: copy then remove the source.
            std::error_code ce;
            if (copyTree(src, target, true, ce)) {
                if (srcDir) fs::remove_all(src, ce);
                else fs::remove(src, ce);
            }
            if (ce) { err(inv, "mv: cannot move '" + srcRaw + "' to '" + destRaw + "': " + ce.message()); status = 1; }
        }
    }
    return status;
}

int cmd_touch(Invocation& inv) {
    if (inv.args.size() < 2) { err(inv, "usage: touch FILE..."); return 1; }
    int status = 0;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        if (inv.args[i].size() > 1 && inv.args[i][0] == '-') { err(inv, "touch: unknown option '" + inv.args[i] + "'"); return 1; }
        std::string abs = inv.rt.resolvePath(inv.args[i]);
        HANDLE h = CreateFileW(toWide(abs).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            h = CreateFileW(toWide(abs).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        if (h == INVALID_HANDLE_VALUE) {
            err(inv, "touch: cannot touch '" + inv.args[i] + "': " + std::to_string(GetLastError()));
            status = 1;
            continue;
        }
        SYSTEMTIME st;
        GetSystemTime(&st);
        SYSTEMTIME lst;
        SystemTimeToTzSpecificLocalTime(nullptr, &st, &lst);
        FILETIME ft;
        SystemTimeToFileTime(&lst, &ft);
        if (!SetFileTime(h, nullptr, nullptr, &ft)) {
            err(inv, "touch: cannot update '" + inv.args[i] + "'");
            status = 1;
        }
        CloseHandle(h);
    }
    return status;
}

int cmd_stat(Invocation& inv) {
    if (inv.args.size() < 2) { err(inv, "usage: stat FILE..."); return 1; }
    int status = 0;
    Theme& th = inv.rt.theme;
    bool c = inv.color;
    auto label = [&](const char* name, const std::string& value) {
        std::string l = std::string("  ") + name + ": ";
        inv.out += (c ? paint(l, fg(th.accent2, true), true) : l) + value + "\n";
    };
    for (size_t i = 1; i < inv.args.size(); ++i) {
        if (inv.args[i].size() > 1 && inv.args[i][0] == '-') { err(inv, "stat: unknown option '" + inv.args[i] + "'"); return 1; }
        FileMeta m = loadMeta(inv.rt.resolvePath(inv.args[i]));
        if (!m.ok) { err(inv, "stat: cannot stat '" + inv.args[i] + "': No such file or directory"); status = 1; continue; }
        if (i > 1) inv.out += "\n";
        label("File", inv.args[i]);
        label("Type", m.typeName);
        label("Mode", modeString(m));
        label("Size", std::to_string(m.size) + " bytes");
        label("Modified", m.mtimeText + ":" + [&]() {
                  FILETIME local{};
                  SYSTEMTIME st{};
                  FileTimeToLocalFileTime(&m.mtime, &local);
                  FileTimeToSystemTime(&local, &st);
                  char b[8];
                  snprintf(b, sizeof(b), "%02u", st.wSecond);
                  return std::string(b);
              }());
        if (inv.args.size() > 1 && i == 1) { /* keep spacing uniform */ }
    }
    return status;
}

// ---------------------------------------------------------------------------
// Markdown and JSON views
// ---------------------------------------------------------------------------

int cmd_md(Invocation& inv) {
    int width = inv.rt.width;
    std::vector<std::string> files;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (a == "--width" || a == "-w") {
            if (i + 1 >= inv.args.size()) { err(inv, "md: option '" + a + "' requires a width"); return 1; }
            long long v = 0;
            if (!parseInt(inv.args[++i], v) || v < 20 || v > 500) { err(inv, "md: width must be between 20 and 500"); return 1; }
            width = static_cast<int>(v);
        } else if (startsWith(a, "--width=")) {
            long long v = 0;
            if (!parseInt(a.substr(8), v) || v < 20 || v > 500) { err(inv, "md: width must be between 20 and 500"); return 1; }
            width = static_cast<int>(v);
        } else if (a == "--") {
            for (++i; i < inv.args.size(); ++i) files.push_back(inv.args[i]);
            break;
        } else if (a.size() > 1 && a[0] == '-') {
            err(inv, "md: unknown option '" + a + "' (usage: md [--width N] [FILE...])");
            return 1;
        } else files.push_back(a);
    }
    std::string source;
    int status = 0;
    if (files.empty()) source = inv.input;
    else {
        for (size_t k = 0; k < files.size(); ++k) {
            std::string data, error;
            if (!readFileBytes(inv.rt.resolvePath(files[k]), data, error)) { err(inv, error); status = 1; continue; }
            if (!source.empty()) source += "\n\n";
            source += data;
        }
    }
    if (!source.empty() || !files.empty()) {
        MarkdownOptions opts;
        opts.width = width;
        opts.color = inv.color;
        opts.theme = &inv.rt.theme;
        inv.out += renderMarkdown(source, opts);
    }
    return status;
}

int cmd_json(Invocation& inv) {
    bool compact = false;
    std::vector<std::string> files;
    bool opts = true;
    for (size_t i = 1; i < inv.args.size(); ++i) {
        const std::string& a = inv.args[i];
        if (opts && a == "--") { opts = false; continue; }
        if (opts && (a == "-c" || a == "--compact")) { compact = true; continue; }
        if (opts && a.size() > 1 && a[0] == '-') { err(inv, "json: unknown option '" + a + "' (usage: json [-c|--compact] [FILE...])"); return 1; }
        files.push_back(a);
    }
    JsonFormatOptions opts2;
    opts2.color = inv.color;
    opts2.compact = compact;
    opts2.theme = &inv.rt.theme;
    int status = 0;
    auto render = [&](const std::string& data, const std::string& label) {
        std::string output, error;
        if (!formatJson(data, opts2, output, error)) {
            err(inv, (label.empty() ? std::string() : label + ": ") + error);
            status = 1;
            return;
        }
        inv.out += output;
    };
    if (files.empty()) {
        render(inv.input, "");
    } else {
        for (const auto& f : files) {
            std::string data, error;
            if (!readFileBytes(inv.rt.resolvePath(f), data, error)) { err(inv, error); status = 1; continue; }
            render(data, f);
        }
    }
    return status;
}

// ---------------------------------------------------------------------------
// Registry
// ---------------------------------------------------------------------------

} // namespace ocl::bi

namespace ocl {

const std::vector<BuiltinDef>& builtinRegistry() {
    using namespace bi;
    static const std::vector<BuiltinDef> reg = {
        {"alias", "shell", "alias [NAME[=VALUE]...]", "List, define or query command aliases", cmd_alias},
        {"basename", "files", "basename PATH [SUFFIX]", "Strip directory and optional suffix from a path", cmd_basename},
        {"break", "shell", "break", "Leave the innermost for loop", cmd_break},
        {"cat", "text", "cat [-n|-b] [FILE...]", "Concatenate files (or stdin) to output", cmd_cat},
        {"cd", "shell", "cd [PATH|-]", "Change the current directory", cmd_cd},
        {"clear", "shell", "clear", "Clear the terminal screen", cmd_clear},
        {"cls", "shell", "cls", "Clear the terminal screen (Windows spelling)", cmd_clear},
        {"continue", "shell", "continue", "Skip to the next iteration of a for loop", cmd_continue},
        {"cp", "files", "cp [-r] SOURCE... DEST", "Copy files or directories", cmd_cp},
        {"cut", "text", "cut -d DELIM -f LIST [FILE...]", "Select delimiter-separated fields from each line", cmd_cut},
        {"dirname", "files", "dirname PATH", "Strip the last path component", cmd_dirname},
        {"echo", "logic", "echo [-n] [-e] [TEXT...]", "Write arguments to output (escapes with -e)", cmd_echo},
        {"env", "shell", "env", "List exported environment variables", cmd_env},
        {"exit", "shell", "exit [CODE]", "Exit the shell or script with an optional status", cmd_exit},
        {"export", "shell", "export [NAME[=VALUE]...]", "Mark variables for child processes or list them", cmd_export},
        {"false", "logic", "false", "Return status 1", cmd_false},
        {"find", "files", "find [PATH...] [-name GLOB] [-iname GLOB] [-type f|d] [-maxdepth N] [-mindepth N]", "Walk directory trees and print matching paths", cmd_find},
        {"grep", "text", "grep [-ivnclqFE] [-e PATTERN]... PATTERN [FILE...]", "Search lines with regular expressions (or -F literals)", cmd_grep},
        {"head", "text", "head [-n N|-c N] [FILE...]", "Output the first lines or bytes", cmd_head},
        {"help", "shell", "help [BUILTIN]", "Show Flow syntax, builtins or one builtin's usage", cmd_help},
        {"history", "shell", "history [-c] [N]", "Show, limit or clear the command history", cmd_history},
        {"json", "ui", "json [-c|--compact] [FILE...]", "Validate, colour and pretty-print JSON from files or stdin", cmd_json},
        {"ls", "files", "ls [-alhrRF1d] [PATH...]", "List directory contents (colour, columns, long mode, recursion)", cmd_ls},
        {"markdown", "ui", "markdown [--width N] [FILE...]", "Render Markdown from files or stdin", cmd_md},
        {"md", "ui", "md [--width N] [FILE...]", "Render Markdown from files or stdin", cmd_md},
        {"mkdir", "files", "mkdir [-p] DIRECTORY...", "Create directories", cmd_mkdir},
        {"mv", "files", "mv SOURCE... DEST", "Move or rename files and directories", cmd_mv},
        {"pwd", "shell", "pwd", "Print the current directory", cmd_pwd},
        {"realpath", "files", "realpath PATH...", "Print resolved absolute paths", cmd_realpath},
        {"rm", "files", "rm [-rf] FILE...", "Remove files or directory trees", cmd_rm},
        {"rmdir", "files", "rmdir DIRECTORY...", "Remove empty directories", cmd_rmdir},
        {"set", "shell", "set [NAME=VALUE...]", "List shell variables or assign new ones", cmd_set},
        {"sort", "text", "sort [-rnuf] [FILE...]", "Sort lines (reverse, numeric, unique, case-fold)", cmd_sort},
        {"stat", "files", "stat FILE...", "Show type, mode, size and modification time", cmd_stat},
        {"tail", "text", "tail [-n N|-c N] [FILE...]", "Output the last lines or bytes", cmd_tail},
        {"test", "logic", "test EXPR / [ EXPR ]", "Evaluate file, string and integer expressions", cmd_test},
        {"theme", "ui", "theme [NAME]", "Show or switch the colour theme (aurora, ember, mono)", cmd_theme},
        {"touch", "files", "touch FILE...", "Create files or update their modification time", cmd_touch},
        {"tr", "text", "tr [-d] [-s] SET1 [SET2]", "Translate, delete or squeeze characters from stdin", cmd_tr},
        {"tree", "files", "tree [-a] [-L DEPTH] [PATH]", "Display a directory tree with colours", cmd_tree},
        {"true", "logic", "true", "Return status 0", cmd_true},
        {"unalias", "shell", "unalias NAME... | unalias -a", "Remove aliases", cmd_unalias},
        {"unset", "shell", "unset NAME...", "Remove shell variables or exported variables", cmd_unset},
        {"uniq", "text", "uniq [-cdi] [FILE]", "Filter adjacent duplicate lines (input may come from stdin)", cmd_uniq},
        {"version", "shell", "version", "Show OpenCLI version and runtime details", cmd_version},
        {"wc", "text", "wc [-lwc] [FILE...]", "Count lines, words and bytes", cmd_wc},
        {"which", "files", "which COMMAND...", "Locate a builtin, alias or executable on PATH", cmd_which},
        {"[", "logic", "[ EXPR ]", "Synonym of test with a closing bracket", cmd_test},
    };
    return reg;
}

const BuiltinDef* findBuiltinDef(std::string_view name) {
    if (!name.empty() && name[0] == '/' && name.size() > 1) name.remove_prefix(1);
    for (const auto& def : builtinRegistry())
        if (name == def.name) return &def;
    return nullptr;
}

const BuiltinDef* Runtime::findBuiltin(std::string_view name) const { return findBuiltinDef(name); }

std::string Runtime::builtinNames() const {
    std::string out;
    for (const auto& def : builtinRegistry()) {
        if (!out.empty()) out.push_back('\n');
        out += def.name;
    }
    return out;
}

std::string Runtime::actionNames() const {
    std::string out;
    for (const auto& def : builtinRegistry()) {
        if (!out.empty()) out.push_back('\n');
        out.push_back('/');
        out += def.name;
    }
    return out;
}

} // namespace ocl

