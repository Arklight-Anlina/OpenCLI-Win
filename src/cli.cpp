#include "line_editor.hpp"
#include "pathutil.hpp"
#include "theme.hpp"
#include "utf8.hpp"

#include <opencli/opencli.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <fcntl.h>
#include <io.h>

namespace {

using namespace ocl;

namespace fs = std::filesystem;

struct Options {
    bool interactive = false;
    bool noBanner = false;
    bool noHistory = false;
    bool showHelp = false;
    bool showVersion = false;
    bool commandSet = false;
    bool fileSet = false;
    std::string command;
    std::string file;
    std::string colorMode = "auto";
    std::string theme = "aurora";
    int width = 0;
    std::vector<std::string> positional;
};

volatile bool g_replMode = false;

BOOL WINAPI ctrlHandler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) return g_replMode ? TRUE : FALSE;
    return FALSE;
}

std::string argToUtf8(const wchar_t* w) { return toUtf8(w ? std::wstring_view(w) : std::wstring_view()); }

void writeHandle(HANDLE h, std::string_view utf8) {
    if (utf8.empty()) return;
    DWORD written = 0;
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

void writeErr(std::string_view text) {
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    writeHandle(h, text);
}

std::string currentDirUtf8() {
    wchar_t buf[32768];
    DWORD n = GetCurrentDirectoryW(32768, buf);
    if (n > 0 && n < 32768) return preferredPath(toUtf8(std::wstring_view(buf, n)));
    return ".";
}

bool isTty(DWORD which) {
    HANDLE h = GetStdHandle(which);
    DWORD mode = 0;
    return h != INVALID_HANDLE_VALUE && h != nullptr && GetConsoleMode(h, &mode) != 0;
}

int consoleWidth() {
    CONSOLE_SCREEN_BUFFER_INFO csbi{};
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetConsoleScreenBufferInfo(h, &csbi)) {
        int w = csbi.srWindow.Right - csbi.srWindow.Left + 1;
        if (w > 0) return w;
    }
    return 80;
}

std::string shellQuote(std::string_view arg) {
    std::string out = "'";
    for (char c : arg) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

std::string joinCommand(const std::vector<std::string>& args) {
    std::string out;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) out.push_back(' ');
        out += shellQuote(args[i]);
    }
    return out;
}

bool parsePositiveInt(const std::string& s, int& out) {
    if (s.empty()) return false;
    long long v = 0;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        v = v * 10 + (c - '0');
        if (v > 100000) return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool parseArgs(const std::vector<std::string>& argv, Options& opt, std::string& error) {
    bool endOfOptions = false;
    for (size_t i = 1; i < argv.size(); ++i) {
        const std::string& a = argv[i];
        if (endOfOptions || opt.positional.size() > 0) {
            opt.positional.push_back(a);
            continue;
        }
        if (a == "--") { endOfOptions = true; continue; }
        if (a == "-h" || a == "--help") { opt.showHelp = true; continue; }
        if (a == "-V" || a == "--version") { opt.showVersion = true; continue; }
        if (a == "-i" || a == "--interactive") { opt.interactive = true; continue; }
        if (a == "--no-banner") { opt.noBanner = true; continue; }
        if (a == "--no-history") { opt.noHistory = true; continue; }
        if (a == "-c" || a == "--command") {
            if (i + 1 >= argv.size()) { error = "option '" + a + "' requires a command string"; return false; }
            opt.commandSet = true;
            opt.command = argv[++i];
            endOfOptions = true; // remaining arguments belong to the command
            continue;
        }
        if (a == "-f" || a == "--file") {
            if (i + 1 >= argv.size()) { error = "option '" + a + "' requires a file path"; return false; }
            opt.fileSet = true;
            opt.file = argv[++i];
            endOfOptions = true; // remaining arguments are passed to the script
            continue;
        }
        if (a == "-w" || a == "--width") {
            if (i + 1 >= argv.size()) { error = "option '" + a + "' requires a column count"; return false; }
            if (!parsePositiveInt(argv[++i], opt.width)) { error = "invalid width '" + argv[i] + "'"; return false; }
            continue;
        }
        if (startsWith(a, "--width=")) {
            if (!parsePositiveInt(a.substr(8), opt.width)) { error = "invalid width '" + a.substr(8) + "'"; return false; }
            continue;
        }
        if (a == "--color") {
            if (i + 1 >= argv.size()) { error = "option '--color' requires auto, always or never"; return false; }
            opt.colorMode = argv[++i];
            continue;
        }
        if (startsWith(a, "--color=")) { opt.colorMode = a.substr(8); continue; }
        if (a == "--theme") {
            if (i + 1 >= argv.size()) { error = "option '--theme' requires a theme name"; return false; }
            opt.theme = argv[++i];
            continue;
        }
        if (startsWith(a, "--theme=")) { opt.theme = a.substr(8); continue; }
        if (a.size() > 1 && a[0] == '-') {
            error = "unknown option '" + a + "'";
            return false;
        }
        opt.positional.push_back(a);
    }
    if (opt.colorMode != "auto" && opt.colorMode != "always" && opt.colorMode != "never") {
        error = "invalid --color value '" + opt.colorMode + "' (expected auto, always or never)";
        return false;
    }
    if (opt.commandSet && opt.fileSet) {
        error = "options -c/--command and -f/--file cannot be combined";
        return false;
    }
    return true;
}

std::string helpText(bool color) {
    const ocl::Theme& th = ocl::themeByName("aurora");
    auto H = [&](std::string_view s) { return color ? ocl::paint(s, ocl::fg(th.accent, true), true) : std::string(s); };
    auto K = [&](std::string_view s) { return color ? ocl::paint(s, ocl::fg(th.accent2, true), true) : std::string(s); };
    std::string o;
    o += H("OpenCLI") + " " OPENCLI_VERSION_STRING " — a colourful Flow shell for Windows 10+\n\n";
    o += H("USAGE") + "\n";
    o += "  ocl [OPTIONS] [SCRIPT.ocl [ARGS...]]\n";
    o += "  ocl [OPTIONS] COMMAND [ARGS...]\n";
    o += "  ocl -c \"SOURCE\"\n\n";
    o += H("OPTIONS") + "\n";
    o += "  -c, --command SOURCE    Execute SOURCE and exit\n";
    o += "  -f, --file PATH         Execute the script file PATH\n";
    o += "  -i, --interactive       Force the interactive REPL\n";
    o += "  -w, --width N           Output width in columns (20..500)\n";
    o += "      --color MODE        auto (default), always or never\n";
    o += "      --theme NAME        aurora (default), ember or mono\n";
    o += "      --no-banner         Hide the REPL banner\n";
    o += "      --no-history        Do not read or write the history file\n";
    o += "  -h, --help              Show this help\n";
    o += "  -V, --version           Show version information\n\n";
    o += "Without a command, script or -c, " + K("ocl") + " starts the REPL on a console\n";
    o += "and reads a script from stdin when input is redirected.\n\n";
    o += H("EXAMPLES") + "\n";
    o += "  ocl -c \"echo 'hello from Flow' |> /md\"\n";
    o += "  ocl /md README.md --width 100\n";
    o += "  ocl examples/demo.ocl arg1 arg2\n";
    o += "  type file.json | ocl /json\n\n";
    o += H("FLOW AT A GLANCE") + "\n";
    o += "  A |> B                     visual pipeline\n";
    o += "  let $x = A |> B            capture output into a variable\n";
    o += "  when TEST { ... } else { ... }   branch on exit status\n";
    o += "  for $f in *.md { /md $f }  loop over words / globs\n";
    o += "  for $l in [ls |> sort] { ... }   loop over pipeline lines\n";
    o += "  /md /json /ls /grep ...    every builtin is also a slash action\n";
    o += "Type 'help' inside ocl for builtin commands and syntax help.\n";
    return o;
}

void printVersion(HANDLE h) {
    std::string v = "ocl " OPENCLI_VERSION_STRING " (OpenCLI Flow shell; runtime opencli_core " OPENCLI_VERSION_STRING ")\n";
    writeHandle(h, v);
}

std::string normalizeHistory(const std::string& source) {
    auto words = splitWhitespace(source);
    std::string out;
    for (size_t i = 0; i < words.size(); ++i) {
        if (i) out.push_back(' ');
        out += words[i];
    }
    return out;
}

/* Continue reading input when quotes, Flow braces/brackets or a trailing backslash are open. */
bool needsContinuation(const std::string& src) {
    int braceDepth = 0, bracketDepth = 0;
    bool inSingle = false, inDouble = false, inComment = false;
    bool escaped = false;
    auto flowForContext = [&](size_t pos) {
        size_t start = pos;
        while (start > 0 && src[start - 1] != '\n' && src[start - 1] != ';' && src[start - 1] != '{' && src[start - 1] != '}')
            --start;
        size_t k = start;
        while (k < pos && (src[k] == ' ' || src[k] == '\t')) ++k;
        return src.compare(k, 4, "for ") == 0;
    };
    for (size_t i = 0; i < src.size(); ++i) {
        char c = src[i];
        if (inComment) {
            if (c == '\n') inComment = false;
            continue;
        }
        if (escaped) { escaped = false; continue; }
        if (inSingle) {
            if (c == '\'') inSingle = false;
            continue;
        }
        if (inDouble) {
            if (c == '\\') { escaped = true; continue; }
            if (c == '"') inDouble = false;
            continue;
        }
        if (c == '\\') { escaped = true; continue; }
        if (c == '\'') { inSingle = true; continue; }
        if (c == '"') { inDouble = true; continue; }
        if (c == '#' && !(i >= 2 && src[i - 1] == '{' && src[i - 2] == '$')) {
            bool boundary = i == 0 || std::isspace(static_cast<unsigned char>(src[i - 1])) ||
                            src[i - 1] == '|' || src[i - 1] == '&' || src[i - 1] == ';' || src[i - 1] == '{' ||
                            src[i - 1] == '}';
            if (boundary) { inComment = true; continue; }
        }
        if (c == '{') {
            if (i > 0 && src[i - 1] == '$') continue; // ${VAR}
            ++braceDepth;
        } else if (c == '}') {
            if (i > 0 && src[i - 1] == '$') continue;
            if (braceDepth > 0) --braceDepth;
        } else if (c == '[') {
            if (bracketDepth > 0 || flowForContext(i)) ++bracketDepth;
        } else if (c == ']') {
            if (bracketDepth > 0) --bracketDepth;
        }
    }
    return braceDepth > 0 || bracketDepth > 0 || inSingle || inDouble || escaped;
}

std::string highlightInput(const std::string& s, const ocl::Theme& th, bool color) {
    if (!color) return s;
    auto styled = [&](std::string_view t, const ocl::Style& st) { return ocl::paint(t, st, true); };
    auto isDelim = [](char c) {
        return std::isspace(static_cast<unsigned char>(c)) || c == '|' || c == '&' || c == ';' || c == '<' || c == '>' ||
               c == '{' || c == '}' || c == '\'' || c == '"' || c == '$' || c == '#';
    };
    std::string out;
    size_t i = 0;
    bool cmdPos = true;
    while (i < s.size()) {
        char c = s[i];
        if (c == '#') {
            out += styled(std::string_view(s).substr(i), ocl::fg(th.muted));
            break;
        }
        if (std::isspace(static_cast<unsigned char>(c))) {
            out.push_back(c);
            ++i;
            continue;
        }
        if (c == '\'' || c == '"') {
            size_t j = i + 1;
            while (j < s.size()) {
                if (c == '"' && s[j] == '\\' && j + 1 < s.size()) { j += 2; continue; }
                if (s[j] == c) { ++j; break; }
                ++j;
            }
            out += styled(std::string_view(s).substr(i, j - i), ocl::fg(th.stringLit));
            i = j;
            cmdPos = false;
            continue;
        }
        if (c == '$') {
            size_t j = i + 1;
            if (j < s.size() && s[j] == '{') {
                size_t close = s.find('}', j + 1);
                j = close == std::string::npos ? s.size() : close + 1;
            } else if (j < s.size() && s[j] == '(') {
                int depth = 1;
                ++j;
                while (j < s.size() && depth > 0) {
                    if (s[j] == '(') ++depth;
                    else if (s[j] == ')') --depth;
                    ++j;
                }
            } else if (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_' || s[j] == '?' ||
                                        s[j] == '$' || s[j] == '#' || s[j] == '*' || s[j] == '@')) {
                while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_')) ++j;
            }
            out += styled(std::string_view(s).substr(i, j - i), ocl::fg(th.info, true));
            i = j;
            continue;
        }
        // Operators.
        static const char* multi[] = {"2>&1", "&>>", "2>>", "|>", "&&", "||", "=>", "&>", "2>", ">>"};
        bool matched = false;
        for (const char* op : multi) {
            size_t n = std::strlen(op);
            if (s.compare(i, n, op) == 0) {
                out += styled(std::string_view(s).substr(i, n), ocl::fg(th.accent2, true));
                i += n;
                if (!std::strcmp(op, "|>") || !std::strcmp(op, "&&") || !std::strcmp(op, "||") || !std::strcmp(op, "&>") ||
                    !std::strcmp(op, "&>>"))
                    cmdPos = true;
                else
                    cmdPos = false;
                matched = true;
                break;
            }
        }
        if (matched) continue;
        if (c == '|' || c == ';' || c == '{' || c == '}') {
            out += styled(std::string_view(s).substr(i, 1), ocl::fg(th.accent2, true));
            ++i;
            cmdPos = true;
            continue;
        }
        if (c == '>' || c == '<') {
            out += styled(std::string_view(s).substr(i, 1), ocl::fg(th.accent2, true));
            ++i;
            cmdPos = false;
            continue;
        }
        // Words.
        size_t j = i;
        while (j < s.size() && !isDelim(s[j])) ++j;
        std::string word = s.substr(i, j - i);
        static const char* keywords[] = {"let", "when", "else", "for", "in", "break", "continue"};
        bool isKeyword = false;
        for (const char* kw : keywords)
            if (word == kw) { isKeyword = true; break; }
        if (isKeyword) {
            out += styled(word, ocl::fg(th.keyword, true));
            if (word == "let" || word == "when" || word == "for") cmdPos = true;
            else if (word == "in") cmdPos = true;
        } else if (cmdPos && j > i) {
            out += styled(word, ocl::fg(th.accent, true));
            cmdPos = false;
        } else {
            out += word;
        }
        i = j;
    }
    return out;
}

void printBanner(HANDLE out, bool color, const ocl::Theme& th, int width, const std::string& themeName) {
    static const char* art[] = {
        R"(  ___                   ____ _     ___ )",
        R"( / _ \ _ __   ___ _ __ / ___| |   |_ _|)",
        R"(| | | | '_ \ / _ \ '_ \ |   | |    | | )",
        R"(| |_| | |_) |  __/ | | | |___| |___ | | )",
        R"( \___/| .__/ \___|_| |_|\____|_____|___|)",
        R"(      |_|                              )",
    };
    std::string text;
    for (const char* aLine : art) {
        ocl::Color a = color ? th.accent2 : ocl::Color{255, 255, 255};
        ocl::Color b = color ? th.accent : ocl::Color{255, 255, 255};
        text += ocl::gradientText(aLine, a, b, color) + "\r\n";
    }
    text += "\r\n";
    std::string tag = "  OpenCLI v" OPENCLI_VERSION_STRING " Flow shell";
    if (color) tag = ocl::paint(tag, ocl::fg(th.accent, true), true);
    std::string meta = "  theme: " + themeName + "  |  width: " + std::to_string(width) + "  |  runtime: opencli_core.dll";
    if (color) meta = ocl::paint(meta, ocl::fg(th.muted), true);
    text += tag + "\r\n" + meta + "\r\n\r\n";
    std::vector<std::pair<std::string, std::string>> tips = {
        {"help", "list builtins and Flow syntax"},
        {"/md README.md", "render Markdown with colour"},
        {"let $x = ls |> sort", "capture a pipeline in a variable"},
        {"for $f in *.cpp { head -n 3 $f }", "loop over words or globs"},
        {"Tab / Ctrl+R", "complete / reverse-search history"},
    };
    for (const auto& t : tips) {
        std::string k = "  " + t.first;
        if (color) k = ocl::paint(k, ocl::fg(th.accent2, true), true);
        if (ocl::displayWidth(ocl::stripAnsi(k)) < 36) {
            int pad = 36 - ocl::displayWidth(ocl::stripAnsi(k));
            k.append(static_cast<size_t>(pad), ' ');
        }
        std::string d = t.second;
        if (color) d = ocl::paint(d, ocl::fg(th.muted), true);
        text += k + d + "\r\n";
    }
    text += "\r\n";
    writeHandle(out, text);
}

int runRepl(opencli::Runtime& rt, const Options& opt, bool color, int width) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    ocl::LineEditor editor;
    std::vector<std::string> seed;
    int hc = rt.historyCount();
    for (int i = 0; i < hc; ++i) seed.push_back(rt.historyGet(i));
    editor.seedHistory(seed);
    editor.setCompletion([&rt](const std::string& line, int cursor, int& rs, int& re) {
        return rt.complete(line, cursor, rs, re);
    });
    ocl::Theme th = ocl::themeByName(opt.theme);
    editor.setHighlighter([th, color](const std::string& text) { return highlightInput(text, th, color); });

    if (!opt.noBanner) printBanner(out, color, th, width, th.name);

    g_replMode = true;
    SetConsoleCtrlHandler(ctrlHandler, TRUE);

    std::string pending;
    int finalCode = 0;
    while (true) {
        std::string prompt;
        if (pending.empty()) {
            prompt = rt.prompt();
        } else {
            prompt = " " + ocl::paint("⋯ ", ocl::fg(th.accent2, true), color) +
                     ocl::paint("Flow block open — close with } and press Enter", ocl::fg(th.muted), color) +
                     ocl::paint(" ", ocl::fg(th.muted), color);
        }
        ocl::LineEditor::Result res = editor.readLine(prompt);
        if (res.status == ocl::LineEditor::Status::Eof) {
            if (!pending.empty()) {
                // Execute whatever was typed on EOF so work is never silently lost.
                std::string src = pending;
                pending.clear();
                rt.execute(src);
                if (rt.shouldExit()) finalCode = rt.exitCode();
            }
            break;
        }
        if (res.status == ocl::LineEditor::Status::Cancelled) {
            pending.clear();
            continue;
        }
        if (res.line.empty() && pending.empty()) continue;
        pending += pending.empty() ? res.line : "\n" + res.line;
        if (needsContinuation(pending)) continue;
        std::string source = pending;
        pending.clear();
        std::string hist = normalizeHistory(source);
        if (!hist.empty()) {
            editor.addHistory(hist);
            rt.historyAdd(hist);
        }
        rt.execute(source);
        if (rt.shouldExit()) {
            finalCode = rt.exitCode();
            break;
        }
    }
    g_replMode = false;
    SetConsoleCtrlHandler(ctrlHandler, FALSE);
    return finalCode;
}

std::string readAllStdin() {
    _setmode(_fileno(stdin), _O_BINARY);
    std::string data;
    char buf[8192];
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof(buf), stdin);
        if (n == 0) break;
        data.append(buf, n);
    }
    return data;
}

} // namespace

int main() {
    // Console I/O is UTF-8 end to end.
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE errh = GetStdHandle(STD_ERROR_HANDLE);
    DWORD outMode = 0, errMode = 0;
    if (GetConsoleMode(out, &outMode)) SetConsoleMode(out, outMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_PROCESSED_OUTPUT);
    if (GetConsoleMode(errh, &errMode)) SetConsoleMode(errh, errMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_PROCESSED_OUTPUT);

    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    std::vector<std::string> argv;
    if (wargv) {
        for (int i = 0; i < wargc; ++i) argv.push_back(argToUtf8(wargv[i]));
        LocalFree(wargv);
    }
    if (argv.empty()) argv.push_back("ocl");

    Options opt;
    std::string parseError;
    if (!parseArgs(argv, opt, parseError)) {
        writeErr("ocl: " + parseError + "\nTry 'ocl --help' for more information.\n");
        return 2;
    }

    bool ttyIn = isTty(STD_INPUT_HANDLE);
    bool ttyOut = isTty(STD_OUTPUT_HANDLE);
    bool color = false;
    if (opt.colorMode == "always") color = true;
    else if (opt.colorMode == "never") color = false;
    else color = ttyOut && std::getenv("NO_COLOR") == nullptr;

    if (opt.showHelp) {
        writeHandle(out, helpText(color));
        return 0;
    }
    if (opt.showVersion) { printVersion(out); return 0; }

    if (!ocl::themeExists(opt.theme)) {
        writeErr("ocl: unknown theme '" + opt.theme + "' (available: " + ocl::themeNames() + ")\n");
        return 2;
    }

    int width = opt.width > 0 ? opt.width : (ttyOut ? consoleWidth() : 80);
    width = ocl::clampInt(width, 20, 500);
    bool consoleOut = ttyOut;
    auto consoleWrite = [consoleOut](std::string_view utf8) {
        if (utf8.empty()) return;
        std::string data;
        if (consoleOut) {
            data.reserve(utf8.size() + 32);
            for (size_t i = 0; i < utf8.size(); ++i) {
                if (utf8[i] == '\n' && (i == 0 || utf8[i - 1] != '\r')) data += "\r\n";
                else data.push_back(utf8[i]);
            }
        } else {
            data.assign(utf8);
        }
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD written = 0;
        WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    };

    opencli::Runtime rt([consoleWrite](const std::string& text) { consoleWrite(text); });
    rt.setColor(color);
    rt.setWidth(width);
    rt.setTheme(opt.theme);

    std::string cwdNow = currentDirUtf8();
    if (!opt.noHistory) {
        std::string home;
        wchar_t buf[32768];
        DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, 32768);
        if (n > 0 && n < 32768) home = toUtf8(std::wstring_view(buf, n));
        if (home.empty()) home = ocl::homeDirectory();
        if (!home.empty()) rt.setHistoryFile(ocl::resolvePath(home, ".opencli_history"));
    }

    auto finish = [&](int status) {
        if (rt.shouldExit()) return rt.exitCode();
        return status;
    };

    if (opt.commandSet) {
        std::vector<std::string> params;
        params.push_back("ocl");
        for (const auto& p : opt.positional) params.push_back(p);
        rt.setArgs(params);
        int st = rt.execute(opt.command);
        return finish(st);
    }

    if (opt.fileSet) {
        std::vector<std::string> params;
        params.push_back(opt.file);
        for (const auto& p : opt.positional) params.push_back(p);
        rt.setArgs(params);
        int st = rt.executeFile(opt.file);
        return finish(st);
    }

    if (opt.interactive) {
        std::vector<std::string> params;
        params.push_back("ocl");
        for (const auto& p : opt.positional) params.push_back(p);
        rt.setArgs(params);
        return runRepl(rt, opt, color, width);
    }

    if (!opt.positional.empty()) {
        const std::string& first = opt.positional[0];
        fs::path candidate = ocl::u8path(ocl::resolvePath(cwdNow, first));
        std::error_code ec;
        bool exists = fs::exists(candidate, ec);
        bool oclExt = ocl::endsWith(ocl::toLowerAscii(first), ".ocl");
        if (exists || oclExt) {
            std::vector<std::string> params;
            params.push_back(first);
            for (size_t i = 1; i < opt.positional.size(); ++i) params.push_back(opt.positional[i]);
            rt.setArgs(params);
            std::string script;
            std::string readErr;
            if (!ocl::readFileBytes(ocl::pathUtf8(candidate), script, readErr)) {
                writeErr("ocl: " + readErr + "\n");
                return 1;
            }
            int st = rt.execute(script);
            return finish(st);
        }
        std::vector<std::string> params;
        params.push_back("ocl");
        rt.setArgs(params);
        std::string cmd = joinCommand(opt.positional);
        int st = rt.execute(cmd);
        return finish(st);
    }

    // No command, script or arguments.
    if (!ttyIn) {
        std::string data = readAllStdin();
        std::vector<std::string> params;
        params.push_back("ocl");
        rt.setArgs(params);
        int st = rt.execute(data);
        return finish(st);
    }
    if (!ttyOut) {
        // Interactive input without a console output: still usable as a plain REPL.
        std::vector<std::string> params;
        params.push_back("ocl");
        rt.setArgs(params);
        return runRepl(rt, opt, color, width);
    }
    std::vector<std::string> params;
    params.push_back("ocl");
    rt.setArgs(params);
    return runRepl(rt, opt, color, width);
}
