#include "process.hpp"

#include "pathutil.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ocl {

namespace {

std::string lowerKey(std::string_view s) { return toLowerAscii(s); }

const std::string* envFind(const std::map<std::string, std::string>& env, std::string_view name) {
    std::string low = lowerKey(name);
    for (const auto& kv : env)
        if (lowerKey(kv.first) == low) return &kv.second;
    return nullptr;
}

std::wstring quoteWinArg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    bool need = arg.find_first_of(L" \t\n\v\"") != std::wstring::npos;
    if (!need) return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') { ++backslashes; continue; }
        if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
            continue;
        }
        out.append(backslashes, L'\\');
        backslashes = 0;
        out.push_back(c);
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::string winErrorText(DWORD code) {
    wchar_t* buf = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::string msg;
    if (n && buf) {
        msg = toUtf8(std::wstring_view(buf, n));
        while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ' || msg.back() == '.'))
            msg.pop_back();
    }
    if (buf) LocalFree(buf);
    if (msg.empty()) msg = "Windows error " + std::to_string(code);
    return msg;
}

std::vector<wchar_t> makeEnvBlock(const std::map<std::string, std::string>& env) {
    std::vector<std::pair<std::string, std::string>> items;
    items.reserve(env.size());
    for (const auto& kv : env) {
        if (kv.first.empty() || kv.first.find('=') != std::string::npos) continue;
        if (kv.second.empty()) continue;
        items.push_back(kv);
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        std::string la = toLowerAscii(a.first), lb = toLowerAscii(b.first);
        if (la != lb) return la < lb;
        return a.first < b.first;
    });
    std::vector<wchar_t> block;
    for (const auto& kv : items) {
        std::wstring entry = toWide(kv.first) + L"=" + toWide(kv.second);
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    if (block.size() == 1) block.push_back(L'\0');
    return block;
}

bool fileExistsRegular(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring findInPath(const std::wstring& name, const std::map<std::string, std::string>& env) {
    if (name.empty()) return {};
    bool hasSep = name.find_first_of(L"/\\") != std::wstring::npos || (name.size() > 1 && name[1] == L':');
    const std::string* pathEnv = envFind(env, "PATH");
    const std::string* pathext = envFind(env, "PATHEXT");
    std::vector<std::wstring> exts;
    auto addExt = [&](const std::string& e) {
        std::string low = toLowerAscii(e);
        if (low == ".exe" || low == ".com" || low == ".bat" || low == ".cmd") {
            std::wstring w = toWide(e);
            if (std::find(exts.begin(), exts.end(), w) == exts.end()) exts.push_back(w);
        }
    };
    bool hasExt = false;
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) {
        std::string e = toLowerAscii(toUtf8(name.substr(dot)));
        hasExt = e == ".exe" || e == ".com" || e == ".bat" || e == ".cmd" || e == ".ps1" || e == ".vbs" || e == ".js";
    }
    if (pathext) {
        std::string pe = *pathext, cur;
        for (char c : pe) {
            if (c == ';') { addExt(cur); cur.clear(); }
            else cur.push_back(c);
        }
        addExt(cur);
    } else {
        for (const char* e : {".COM", ".EXE", ".BAT", ".CMD"}) addExt(e);
    }
    if (hasSep) {
        std::wstring base = name;
        if (fileExistsRegular(base)) return base;
        if (!hasExt)
            for (const auto& e : exts)
                if (fileExistsRegular(base + e)) return base + e;
        return {};
    }
    if (pathEnv) {
        std::string path = *pathEnv, dir;
        auto tryDir = [&](const std::string& d) -> std::wstring {
            if (d.empty()) return {};
            std::wstring wd = toWide(d);
            std::wstring prefix = wd;
            if (!prefix.empty() && prefix.back() != L'\\' && prefix.back() != L'/') prefix.push_back(L'\\');
            std::wstring base = prefix + name;
            if (hasExt) {
                if (fileExistsRegular(base)) return base;
                return {};
            }
            for (const auto& e : exts) {
                std::wstring cand = base + e;
                if (fileExistsRegular(cand)) return cand;
            }
            if (fileExistsRegular(base)) return base;
            return {};
        };
        for (char c : path) {
            if (c == ';') {
                std::wstring found = tryDir(dir);
                if (!found.empty()) return found;
                dir.clear();
            } else dir.push_back(c);
        }
        std::wstring found = tryDir(dir);
        if (!found.empty()) return found;
    }
    return {};
}

struct LaunchPlan {
    std::wstring app;
    std::wstring cmdline;
    std::string error;
};

LaunchPlan makeLaunchPlan(const std::vector<std::string>& args, const std::map<std::string, std::string>& env,
                          const std::string& cwd) {
    LaunchPlan plan;
    if (args.empty()) { plan.error = "empty command"; return plan; }
    // Resolve relative paths containing separators against the runtime cwd.
    std::string command = args[0];
    bool hasSep = command.find_first_of("/\\") != std::string::npos || (command.size() > 1 && command[1] == ':');
    std::string probe = command;
    if (hasSep && !(command.size() > 1 && command[1] == ':')) {
        std::filesystem::path p = u8path(command);
        if (p.is_relative()) probe = pathUtf8((u8path(cwd) / p).lexically_normal());
    }
    std::wstring resolved = findInPath(toWide(probe), env);
    if (resolved.empty() && hasSep) resolved = findInPath(toWide(command), env);
    if (resolved.empty()) {
        plan.error = "'" + command + "' is not recognized as a command (not a builtin and not found in PATH)";
        return plan;
    }
    std::string ext;
    size_t dot = resolved.find_last_of(L'.');
    if (dot != std::wstring::npos) ext = toLowerAscii(toUtf8(resolved.substr(dot)));
    std::wstring rest;
    for (size_t i = 1; i < args.size(); ++i) {
        rest += L" ";
        rest += quoteWinArg(toWide(args[i]));
    }
    if (ext == ".cmd" || ext == ".bat") {
        const std::string* comspec = envFind(env, "ComSpec");
        std::wstring cmdExe = comspec ? toWide(*comspec) : L"C:\\Windows\\System32\\cmd.exe";
        std::wstring inner = quoteWinArg(resolved) + rest;
        plan.app = cmdExe;
        plan.cmdline = quoteWinArg(cmdExe) + L" /d /s /c \"" + inner + L"\"";
        return plan;
    }
    plan.app = resolved;
    plan.cmdline = quoteWinArg(resolved) + rest;
    return plan;
}

struct PipeSet {
    HANDLE inRead = nullptr, inWrite = nullptr;
    HANDLE outRead = nullptr, outWrite = nullptr;
    HANDLE errRead = nullptr, errWrite = nullptr;
};

void closeHandle(HANDLE& h) {
    if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    h = nullptr;
}

void closePipes(PipeSet& p) {
    closeHandle(p.inRead); closeHandle(p.inWrite);
    closeHandle(p.outRead); closeHandle(p.outWrite);
    closeHandle(p.errRead); closeHandle(p.errWrite);
}

void readAll(HANDLE h, std::string* dst) {
    char buf[8192];
    DWORD got = 0;
    while (ReadFile(h, buf, sizeof(buf), &got, nullptr) && got > 0) dst->append(buf, got);
}

bool runProcess(const LaunchPlan& plan, const std::map<std::string, std::string>& env, const std::string& cwd,
                STARTUPINFOW& si, PROCESS_INFORMATION& pi, DWORD flags, std::string& error) {
    auto envBlock = makeEnvBlock(env);
    std::wstring cmd = plan.cmdline;
    std::wstring cwdW = toWide(preferredPath(cwd));
    DWORD createFlags = flags | CREATE_UNICODE_ENVIRONMENT;
    BOOL ok = CreateProcessW(plan.app.c_str(), cmd.data(), nullptr, nullptr, TRUE, createFlags, envBlock.data(),
                             cwdW.c_str(), &si, &pi);
    if (!ok) {
        error = "cannot start '" + toUtf8(plan.app) + "': " + winErrorText(GetLastError());
        return false;
    }
    return true;
}

} // namespace

std::string resolveExecutable(const std::string& name, const std::map<std::string, std::string>& env,
                              const std::string& cwd) {
    if (name.empty()) return {};
    (void)cwd;
    std::wstring found = findInPath(toWide(name), env);
    return found.empty() ? std::string() : toUtf8(found);
}

ExternalRun runExternalPassthrough(const std::vector<std::string>& args, const std::map<std::string, std::string>& env,
                                   const std::string& cwd, std::string& err) {
    ExternalRun result;
    LaunchPlan plan = makeLaunchPlan(args, env, cwd);
    if (!plan.error.empty()) { err = plan.error; result.status = 127; return result; }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::string lerr;
    if (!runProcess(plan, env, cwd, si, pi, 0, lerr)) {
        err = lerr;
        result.status = 127;
        return result;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    result.launched = true;
    result.status = static_cast<int>(code);
    return result;
}

ExternalRun runExternalCapture(const std::vector<std::string>& args, const std::map<std::string, std::string>& env,
                               const std::string& cwd, bool hasInput, const std::string* input, std::string& out,
                               std::string& err) {
    ExternalRun result;
    LaunchPlan plan = makeLaunchPlan(args, env, cwd);
    if (!plan.error.empty()) { err = plan.error; result.status = 127; return result; }
    PipeSet pipes;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    auto makePipe = [&](HANDLE& rd, HANDLE& wr) -> bool {
        if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        return true;
    };
    bool ok = makePipe(pipes.outRead, pipes.outWrite) && makePipe(pipes.errRead, pipes.errWrite);
    if (ok && hasInput) ok = makePipe(pipes.inRead, pipes.inWrite);
    if (!ok) {
        err = "cannot create pipes: " + winErrorText(GetLastError());
        closePipes(pipes);
        result.status = 127;
        return result;
    }
    HANDLE nulIn = nullptr;
    if (!hasInput) {
        nulIn = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (nulIn == INVALID_HANDLE_VALUE) {
            err = "cannot open NUL: " + winErrorText(GetLastError());
            nulIn = nullptr;
            closePipes(pipes);
            result.status = 127;
            return result;
        }
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hasInput ? pipes.inRead : nulIn;
    si.hStdOutput = pipes.outWrite;
    si.hStdError = pipes.errWrite;
    PROCESS_INFORMATION pi{};
    std::string lerr;
    if (!runProcess(plan, env, cwd, si, pi, CREATE_NO_WINDOW, lerr)) {
        err = lerr;
        closePipes(pipes);
        closeHandle(nulIn);
        result.status = 127;
        return result;
    }
    // Parent no longer needs the child's ends.
    closeHandle(pipes.outWrite);
    closeHandle(pipes.errWrite);
    if (hasInput) closeHandle(pipes.inRead);
    else closeHandle(nulIn);

    std::thread writer;
    if (hasInput && input) {
        writer = std::thread([h = pipes.inWrite, data = input]() {
            size_t off = 0;
            while (off < data->size()) {
                DWORD chunk = static_cast<DWORD>(std::min<size_t>(data->size() - off, 65536));
                DWORD written = 0;
                if (!WriteFile(h, data->data() + off, chunk, &written, nullptr) || written == 0) break;
                off += written;
            }
            CloseHandle(h);
        });
        pipes.inWrite = nullptr; // owned by the writer thread
    } else {
        closeHandle(pipes.inWrite);
    }
    HANDLE outRead = pipes.outRead, errRead = pipes.errRead;
    std::thread tOut([outRead, &out]() { readAll(outRead, &out); CloseHandle(outRead); });
    std::thread tErr([errRead, &err]() { readAll(errRead, &err); CloseHandle(errRead); });
    if (writer.joinable()) writer.join();
    tOut.join();
    tErr.join();
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    result.launched = true;
    result.status = static_cast<int>(code);
    return result;
}

} // namespace ocl
