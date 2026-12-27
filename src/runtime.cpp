#include "runtime.hpp"

#include "builtins.hpp"
#include "jsonfmt.hpp"
#include "pathutil.hpp"
#include "process.hpp"
#include "theme.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <system_error>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ocl {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxHistory = 1000;
constexpr int kMaxExpansionDepth = 24;

std::string lower(std::string_view s) { return toLowerAscii(s); }

auto findEnvKey(std::map<std::string, std::string>& env, std::string_view name) {
    std::string low = lower(name);
    for (auto it = env.begin(); it != env.end(); ++it)
        if (lower(it->first) == low) return it;
    return env.end();
}

auto findEnvKey(const std::map<std::string, std::string>& env, std::string_view name) {
    std::string low = lower(name);
    for (auto it = env.begin(); it != env.end(); ++it)
        if (lower(it->first) == low) return it;
    return env.end();
}

size_t consumeDollarParen(std::string_view s, size_t i) {
    if (i + 1 >= s.size() || s[i] != '$' || s[i + 1] != '(') return i;
    i += 2;
    int depth = 1;
    while (i < s.size() && depth > 0) {
        char c = s[i];
        if (c == '\\' && i + 1 < s.size()) { i += 2; continue; }
        if (c == '\'') {
            ++i;
            while (i < s.size() && s[i] != '\'') ++i;
            if (i < s.size()) ++i;
            continue;
        }
        if (c == '"') {
            ++i;
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < s.size()) { i += 2; continue; }
                if (s[i] == '$' && i + 1 < s.size() && s[i + 1] == '(') { i = consumeDollarParen(s, i); continue; }
                ++i;
            }
            if (i < s.size()) ++i;
            continue;
        }
        if (c == '$' && i + 1 < s.size() && s[i + 1] == '(') { i = consumeDollarParen(s, i); continue; }
        if (c == '(') ++depth;
        else if (c == ')') --depth;
        ++i;
    }
    return i;
}

std::string gitBranch(const std::string& cwd) {
    fs::path dir = u8path(cwd);
    for (int guard = 0; guard < 64; ++guard) {
        std::error_code ec;
        fs::path dot = dir / ".git";
        fs::file_status st = fs::symlink_status(dot, ec);
        if (!ec && fs::exists(st)) {
            fs::path gitDir = dot;
            if (fs::is_regular_file(st)) {
                std::string file, err;
                if (!readFileBytes(pathUtf8(dot), file, err)) return {};
                std::string t = trim(file);
                if (istartsWith(t, "gitdir:")) gitDir = u8path(trim(t.substr(7)));
                if (gitDir.is_relative()) gitDir = dir / gitDir;
            }
            std::string head, err;
            if (!readFileBytes(pathUtf8(gitDir / "HEAD"), head, err)) return {};
            std::string h = trim(head);
            const std::string prefix = "ref: refs/heads/";
            if (startsWith(h, prefix)) return h.substr(prefix.size());
            if (!h.empty()) return "@" + h.substr(0, std::min<size_t>(7, h.size()));
            return {};
        }
        fs::path parent = dir.parent_path();
        if (parent == dir || parent.empty()) break;
        dir = parent;
    }
    return {};
}

std::string shortenLeft(const std::string& text, int maxCols) {
    if (displayWidth(text) <= maxCols) return text;
    std::vector<size_t> starts;
    for (size_t i = 0; i < text.size();) {
        starts.push_back(i);
        nextCodepoint(text, i);
    }
    int w = 0;
    size_t cut = text.size();
    for (size_t k = starts.size(); k > 0; --k) {
        size_t p = starts[k - 1];
        size_t q = p;
        uint32_t cp = nextCodepoint(text, q);
        int cw = codepointWidth(cp);
        if (w + cw > maxCols - 1) break;
        w += cw;
        cut = p;
    }
    return "…" + text.substr(cut);
}

bool isAssignmentRaw(const std::string& raw, std::string& name, std::string& valueRaw) {
    size_t eq = raw.find('=');
    if (eq == std::string::npos || eq == 0) return false;
    if (!(std::isalpha(static_cast<unsigned char>(raw[0])) || raw[0] == '_')) return false;
    for (size_t i = 1; i < eq; ++i)
        if (!(std::isalnum(static_cast<unsigned char>(raw[i])) || raw[i] == '_')) return false;
    name = raw.substr(0, eq);
    valueRaw = raw.substr(eq + 1);
    return true;
}

} // namespace

Runtime::Runtime() {
    wchar_t buf[32768];
    DWORD n = GetCurrentDirectoryW(32768, buf);
    if (n > 0 && n < 32768) cwd = preferredPath(toUtf8(std::wstring_view(buf, n)));
    else cwd = "C:\\";
    theme = themeByName("aurora");
    // Capture the process environment in UTF-8.
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        const wchar_t* p = block;
        while (*p) {
            std::wstring entry(p);
            p += entry.size() + 1;
            if (!entry.empty() && entry[0] == L'=') continue; // per-drive current directory entries
            size_t eq = entry.find(L'=');
            if (eq == std::wstring::npos || eq == 0) continue;
            env[toUtf8(std::wstring_view(entry.data(), eq))] = toUtf8(std::wstring_view(entry.data() + eq + 1, entry.size() - eq - 1));
        }
        FreeEnvironmentStringsW(block);
    }
    params = {"ocl"};
}

void Runtime::writeRaw(std::string_view data) {
    if (data.empty()) return;
    if (callback) callback(data.data(), data.size(), callbackUser);
    else {
        std::fwrite(data.data(), 1, data.size(), stdout);
        std::fflush(stdout);
    }
}

std::string Runtime::errorText(std::string_view msg) const {
    if (!color) return "ocl: " + std::string(msg) + "\n";
    return paint("✖ ocl", fg(theme.error, true), true) + paint(": ", fg(theme.error), true) + std::string(msg) + "\n";
}

std::string Runtime::dim(std::string_view text) const { return paint(text, fg(theme.muted), color); }
std::string Runtime::success(std::string_view text) const { return paint(text, fg(theme.success), color); }

// ---------------------------------------------------------------------------
// Variables / environment
// ---------------------------------------------------------------------------

std::string Runtime::getVar(std::string_view name) const {
    if (name == "PWD") return cwd;
    auto it = vars.find(std::string(name));
    if (it != vars.end()) return it->second;
    auto eit = findEnvKey(env, name);
    if (eit != env.end()) return eit->second;
    return {};
}

std::string Runtime::getVar(std::string_view name, const std::map<std::string, std::string>& overrides) const {
    std::string low = lower(name);
    for (const auto& kv : overrides)
        if (lower(kv.first) == low) return kv.second;
    return getVar(name);
}

void Runtime::setVar(const std::string& name, const std::string& value, bool inheritExport) {
    vars[name] = value;
    if (inheritExport) {
        auto e = findEnvKey(env, name);
        if (e != env.end()) e->second = value;
    }
}

void Runtime::exportVar(const std::string& name, const std::string& value) {
    vars[name] = value;
    setEnv(name, value);
}

void Runtime::unsetVar(const std::string& name) {
    vars.erase(name);
    unsetEnv(name);
}

std::string Runtime::getEnv(std::string_view name) const {
    auto it = findEnvKey(env, name);
    return it == env.end() ? std::string() : it->second;
}

bool Runtime::hasEnv(std::string_view name) const { return findEnvKey(env, name) != env.end(); }

void Runtime::setEnv(const std::string& name, const std::string& value) {
    auto it = findEnvKey(env, name);
    if (it != env.end()) it->second = value;
    else env[name] = value;
}

void Runtime::unsetEnv(const std::string& name) {
    std::string low = lower(name);
    for (auto it = env.begin(); it != env.end();) {
        if (lower(it->first) == low) it = env.erase(it);
        else ++it;
    }
}

std::map<std::string, std::string> Runtime::sortedEnv(const std::map<std::string, std::string>& overrides) const {
    std::map<std::string, std::string> merged = env;
    for (const auto& kv : overrides) {
        auto it = findEnvKey(merged, kv.first);
        if (it != merged.end()) it->second = kv.second;
        else merged[kv.first] = kv.second;
    }
    return merged;
}

std::vector<std::pair<std::string, std::string>> Runtime::sortedVars() const {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& kv : vars) {
        if (kv.first == "OLDPWD" && kv.second.empty()) continue;
        out.emplace_back(kv.first, kv.second);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// ---------------------------------------------------------------------------
// Filesystem / history
// ---------------------------------------------------------------------------

std::string Runtime::currentDirectory() const { return cwd; }

std::string Runtime::resolvePath(std::string_view path) const { return ocl::resolvePath(cwd, path); }

bool Runtime::changeDirectory(std::string_view path, std::string& error) {
    std::string abs = ocl::resolvePath(cwd, path);
    std::error_code ec;
    fs::path p = u8path(abs);
    fs::file_status st = fs::status(p, ec);
    if (ec || !fs::exists(st)) {
        error = "no such directory: " + std::string(path);
        return false;
    }
    if (!fs::is_directory(st)) {
        error = "not a directory: " + std::string(path);
        return false;
    }
    fs::path canon = fs::weakly_canonical(p, ec);
    if (!ec) abs = preferredPath(pathUtf8(canon));
    std::string old = cwd;
    cwd = abs;
    vars["OLDPWD"] = old;
    return true;
}

void Runtime::loadHistoryFile(const std::string& path) {
    std::string data, error;
    if (!readFileBytes(path, data, error)) return;
    auto lines = splitLines(data);
    history.clear();
    for (const auto& l : lines) {
        if (l.empty()) continue;
        history.push_back(l);
    }
    if (history.size() > kMaxHistory) history.erase(history.begin(), history.end() - static_cast<std::ptrdiff_t>(kMaxHistory));
}

void Runtime::saveHistoryFile() {
    if (historyFile.empty() || subshell) return;
    std::string data;
    for (const auto& l : history) data += l + "\n";
    std::string error;
    writeFileBytes(historyFile, data, false, error);
}

void Runtime::setHistoryFile(const std::string& path) {
    historyFile = path;
    loadHistoryFile(path);
}

void Runtime::addHistory(const std::string& line) {
    if (subshell) return;
    if (trim(line).empty()) return;
    if (!history.empty() && history.back() == line) return;
    history.push_back(line);
    if (history.size() > kMaxHistory) history.erase(history.begin());
    saveHistoryFile();
}

void Runtime::clearHistory() {
    history.clear();
    saveHistoryFile();
}

// ---------------------------------------------------------------------------
// Expansion
// ---------------------------------------------------------------------------

std::string Runtime::expandDollarBraced(const std::string& expr, bool) {
    if (expr.empty()) return {};
    auto param = [&](size_t idx) -> std::string {
        if (idx == 0) return params.empty() ? "ocl" : params[0];
        return idx < params.size() ? params[idx] : std::string();
    };
    auto joinParams = [&]() {
        std::string out;
        for (size_t k = 1; k < params.size(); ++k) {
            if (k > 1) out.push_back(' ');
            out += params[k];
        }
        return out;
    };
    if (expr[0] == '#' && expr.size() > 1) {
        std::string inner = expr.substr(1);
        std::string val;
        if (std::all_of(inner.begin(), inner.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
            long long idx = 0;
            for (char c : inner) idx = idx * 10 + (c - '0');
            val = param(static_cast<size_t>(idx));
        } else val = getVar(inner);
        size_t count = 0;
        for (size_t i = 0; i < val.size();) { nextCodepoint(val, i); ++count; }
        return std::to_string(count);
    }
    if (expr == "?") return std::to_string(lastStatus);
    if (expr == "$") return std::to_string(GetCurrentProcessId());
    if (expr == "#") return std::to_string(params.size() > 1 ? params.size() - 1 : 0);
    if (expr == "*" || expr == "@") return joinParams();
    if (std::all_of(expr.begin(), expr.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
        long long idx = 0;
        for (char c : expr) idx = idx * 10 + (c - '0');
        if (idx < 0) return {};
        return param(static_cast<size_t>(idx));
    }
    return getVar(expr);
}

bool Runtime::expandDollar(const std::string& raw, size_t& i, bool splitAndGlob, bool quoted,
                           std::vector<std::pair<std::string, bool>>& fields, std::string& cur, bool& hasField,
                           bool& curGlob, std::string& error) {
    auto flush = [&]() {
        fields.emplace_back(cur, splitAndGlob && curGlob && hasWildcard(cur));
        cur.clear();
        hasField = false;
        curGlob = false;
    };
    auto appendValue = [&](const std::string& val, bool splitNow) {
        if (!splitNow) {
            cur += val;
            hasField = true;
            return;
        }
        auto pieces = splitWhitespace(val);
        if (pieces.empty()) return;
        cur += pieces[0];
        hasField = true;
        curGlob = true;
        for (size_t k = 1; k < pieces.size(); ++k) {
            flush();
            cur = pieces[k];
            hasField = true;
            curGlob = true;
        }
    };
    if (raw[i] != '$') return true;
    if (i + 1 >= raw.size()) {
        cur.push_back('$');
        hasField = true;
        ++i;
        return true;
    }
    char next = raw[i + 1];
    bool allowSplit = splitAndGlob && !quoted;
    if (next == '(') {
        size_t end = consumeDollarParen(raw, i);
        if (end <= i + 2 || raw[end - 1] != ')') {
            error = "unterminated command substitution";
            return false;
        }
        std::string src = raw.substr(i + 2, end - i - 3);
        bool ok = false;
        std::string val = commandSubstitution(src, ok, error);
        if (!ok) return false;
        appendValue(trimTrailingNewlines(val), allowSplit);
        i = end;
        return true;
    }
    if (next == '{') {
        size_t end = raw.find('}', i + 2);
        if (end == std::string::npos) {
            error = "unterminated ${...} expansion";
            return false;
        }
        std::string val = expandDollarBraced(raw.substr(i + 2, end - i - 2), quoted);
        appendValue(val, allowSplit);
        i = end + 1;
        return true;
    }
    auto paramAt = [&](size_t idx) -> std::string {
        if (idx == 0) return params.empty() ? "ocl" : params[0];
        return idx < params.size() ? params[idx] : std::string();
    };
    auto joinParams = [&]() {
        std::string out;
        for (size_t k = 1; k < params.size(); ++k) {
            if (k > 1) out.push_back(' ');
            out += params[k];
        }
        return out;
    };
    if (next == '?') { appendValue(std::to_string(lastStatus), false); i += 2; return true; }
    if (next == '$') { appendValue(std::to_string(GetCurrentProcessId()), false); i += 2; return true; }
    if (next == '#') { appendValue(std::to_string(params.size() > 1 ? params.size() - 1 : 0), false); i += 2; return true; }
    if (next == '*' || next == '@') { appendValue(joinParams(), allowSplit); i += 2; return true; }
    if (next >= '0' && next <= '9') {
        appendValue(paramAt(static_cast<size_t>(next - '0')), false);
        i += 2;
        return true;
    }
    if (std::isalpha(static_cast<unsigned char>(next)) || next == '_') {
        size_t j = i + 1;
        while (j < raw.size() && (std::isalnum(static_cast<unsigned char>(raw[j])) || raw[j] == '_')) ++j;
        std::string name = raw.substr(i + 1, j - i - 1);
        appendValue(getVar(name), allowSplit);
        i = j;
        return true;
    }
    cur.push_back('$');
    hasField = true;
    ++i;
    return true;
}

std::unique_ptr<Runtime> Runtime::makeSubshell(std::string* capture) const {
    auto sub = std::make_unique<Runtime>(*this);
    sub->callback = &Runtime::captureCallback;
    sub->callbackUser = capture;
    sub->subshell = true;
    sub->directExternal = false;
    sub->color = false;
    sub->historyFile.clear();
    sub->history.clear();
    sub->loopDepth = 0;
    sub->control = FlowControl::None;
    sub->exitRequested = false;
    sub->exitCode = 0;
    sub->expansionDepth = expansionDepth + 1;
    return sub;
}

void Runtime::captureCallback(const char* data, size_t length, void* user) {
    if (user) static_cast<std::string*>(user)->append(data, length);
}

std::string Runtime::commandSubstitution(const std::string& source, bool& ok, std::string& error) {
    ok = false;
    if (expansionDepth >= kMaxExpansionDepth) {
        error = "command substitution nested too deeply";
        return {};
    }
    std::string captured;
    std::unique_ptr<Runtime> sub = makeSubshell(&captured);
    sub->execute(source);
    if (sub->lastStatus == 2 && !sub->lastError.empty()) {
        // Syntax errors inside a substitution are reported relative to the substitution.
        error = sub->lastError;
        return {};
    }
    ok = true;
    (void)error;
    return captured;
}

bool Runtime::expandWord(const std::string& raw, bool splitAndGlob, std::vector<std::string>& out, std::string& error) {
    out.clear();
    error.clear();
    if (expansionDepth > kMaxExpansionDepth) {
        error = "expansion nested too deeply";
        return false;
    }
    std::vector<std::pair<std::string, bool>> fields;
    std::string cur;
    bool hasField = false, curGlob = false;
    auto flush = [&]() {
        fields.emplace_back(cur, splitAndGlob && curGlob && hasWildcard(cur));
        cur.clear();
        hasField = false;
        curGlob = false;
    };
    size_t i = 0;
    // Leading tilde expands to the user's home directory, even in assignment/redirect context.
    if (!raw.empty() && raw[0] == '~' && (raw.size() == 1 || raw[1] == '/' || raw[1] == '\\')) {
        cur += homeDirectory();
        hasField = true;
        i = 1;
    }
    while (i < raw.size()) {
        char c = raw[i];
        if (c == '\'') {
            ++i;
            hasField = true;
            while (i < raw.size() && raw[i] != '\'') cur.push_back(raw[i++]);
            if (i >= raw.size()) { error = "unterminated single quote"; return false; }
            ++i;
            continue;
        }
        if (c == '"') {
            ++i;
            hasField = true;
            bool closed = false;
            while (i < raw.size()) {
                char d = raw[i];
                if (d == '"') { ++i; closed = true; break; }
                if (d == '\\' && i + 1 < raw.size()) {
                    char e = raw[i + 1];
                    if (e == '"' || e == '\\' || e == '$' || e == '`') { cur.push_back(e); i += 2; }
                    else if (e == '\n') { i += 2; }
                    else { cur.push_back('\\'); ++i; }
                    continue;
                }
                if (d == '$') {
                    if (i + 1 < raw.size() && raw[i + 1] == '@') {
                        i += 2;
                        std::vector<std::string> a;
                        for (size_t k = 1; k < params.size(); ++k) a.push_back(params[k]);
                        if (!a.empty()) {
                            if (a.size() == 1) {
                                cur += a[0];
                            } else {
                                cur += a[0];
                                fields.emplace_back(cur, false);
                                cur.clear();
                                for (size_t k = 1; k + 1 < a.size(); ++k) fields.emplace_back(a[k], false);
                                cur = a.back();
                            }
                            hasField = true;
                        }
                        continue;
                    }
                    if (!expandDollar(raw, i, splitAndGlob, true, fields, cur, hasField, curGlob, error)) return false;
                    continue;
                }
                cur.push_back(d);
                ++i;
            }
            if (!closed) { error = "unterminated double quote"; return false; }
            continue;
        }
        if (c == '\\') {
            ++i;
            if (i < raw.size()) {
                cur.push_back(raw[i++]);
                hasField = true;
            }
            continue;
        }
        if (c == '$') {
            if (!expandDollar(raw, i, splitAndGlob, false, fields, cur, hasField, curGlob, error)) return false;
            continue;
        }
        cur.push_back(c);
        hasField = true;
        if (splitAndGlob && (c == '*' || c == '?' || c == '[')) curGlob = true;
        ++i;
    }
    if (hasField) flush();
    for (auto& f : fields) {
        if (splitAndGlob && f.second && hasWildcard(f.first)) {
            auto matches = expandGlob(f.first, cwd);
            if (!matches.empty()) {
                for (auto& m : matches) out.push_back(std::move(m));
                continue;
            }
        }
        out.push_back(std::move(f.first));
    }
    return true;
}

// ---------------------------------------------------------------------------
// Execution
// ---------------------------------------------------------------------------

void Runtime::setLastError(const std::string& message) { lastError = message; }

int Runtime::execute(std::string_view source) {
    if (exitRequested) return exitCode;
    std::string prepared = prepareSource(source);
    LexResult lr = lexSource(prepared);
    if (!lr.ok) {
        setLastError(lr.error);
        writeRaw(errorText(lr.error));
        lastStatus = 2;
        return 2;
    }
    ParseResult pr = parseTokens(std::move(lr.tokens), aliases);
    if (!pr.ok) {
        setLastError(pr.error);
        writeRaw(errorText(pr.error));
        lastStatus = 2;
        return 2;
    }
    lastError.clear();
    int status = runBlock(pr.program);
    lastStatus = status;
    return status;
}

int Runtime::executeFile(std::string_view path) {
    if (exitRequested) return exitCode;
    std::string abs = ocl::resolvePath(cwd, path);
    std::string data, error;
    if (!readFileBytes(abs, data, error)) {
        setLastError(error);
        writeRaw(errorText(error));
        lastStatus = 1;
        return 1;
    }
    return execute(data);
}

int Runtime::runBlock(const Block& block) {
    int status = 0;
    bool any = false;
    for (const auto& st : block.statements) {
        status = runStatement(st, nullptr, false, nullptr);
        any = true;
        lastStatus = status;
        if (exitRequested) break;
        if (control != FlowControl::None) break;
    }
    if (!any) status = 0;
    lastStatus = status;
    return status;
}

int Runtime::runStatement(const Statement& st, const std::string* input, bool capture, std::string* captured) {
    int status = 0;
    switch (st.kind) {
    case Statement::Kind::Command:
        status = runChain(st.chain, input, capture, captured);
        break;
    case Statement::Kind::Capture: {
        std::string buf;
        status = runChain(st.chain, input, true, &buf);
        std::string value = trimTrailingNewlines(buf);
        vars[st.name] = value;
        if (exitRequested) break;
        break;
    }
    case Statement::Kind::When: {
        std::string ignored;
        int cond = runChain(st.chain, nullptr, true, &ignored);
        if (exitRequested) { status = cond; break; }
        if (cond == 0) {
            if (st.body.statements.empty()) status = 0;
            else status = runBlock(st.body);
        } else if (!st.elseBody.statements.empty()) {
            status = runBlock(st.elseBody);
        } else status = 0;
        break;
    }
    case Statement::Kind::For: {
        std::vector<std::string> values;
        if (st.bracketSource) {
            std::string buf;
            runChain(st.chain, input, true, &buf);
            if (exitRequested) { status = exitCode; break; }
            values = splitLines(buf);
        } else {
            for (const auto& raw : st.words) {
                std::vector<std::string> expanded;
                std::string error;
                if (!expandWord(raw, true, expanded, error)) {
                    writeRaw(errorText(error));
                    setLastError(error);
                    status = 1;
                    lastStatus = status;
                    return status;
                }
                for (auto& e : expanded) values.push_back(std::move(e));
            }
        }
        int loopStatus = values.empty() ? 0 : lastStatus;
        ++loopDepth;
        for (const auto& val : values) {
            setVar(st.name, val);
            loopStatus = runBlock(st.body);
            if (exitRequested) break;
            if (control == FlowControl::Break) { control = FlowControl::None; break; }
            if (control == FlowControl::Continue) { control = FlowControl::None; continue; }
            if (control != FlowControl::None) break;
        }
        --loopDepth;
        status = loopStatus;
        break;
    }
    }
    lastStatus = status;
    return status;
}

int Runtime::runChain(const std::vector<ChainItem>& chain, const std::string* input, bool capture,
                      std::string* captured) {
    int status = 0;
    bool skip = false;
    std::string localCapture;
    std::string* cap = captured ? captured : &localCapture;
    for (const auto& item : chain) {
        if (!skip) {
            status = runPipeline(item.pipeline, input, capture, cap);
        }
        if (exitRequested) break;
        if (item.opAfter == ChainOp::And) skip = status != 0;
        else if (item.opAfter == ChainOp::Or) skip = status == 0;
        else skip = false;
    }
    lastStatus = status;
    return status;
}

int Runtime::runPipeline(const Pipeline& pipe, const std::string* input, bool capture, std::string* captured) {
    std::string prevOut;
    int status = 0;
    const size_t lastIdx = pipe.stages.size() - 1;
    for (size_t idx = 0; idx < pipe.stages.size(); ++idx) {
        const Stage& st = pipe.stages[idx];
        // 1. Expand assignments and regular arguments.
        std::map<std::string, std::string> assigns;
        std::vector<std::string> args;
        bool collectingAssigns = true;
        for (const auto& raw : st.words) {
            std::string aname, avalRaw;
            if (collectingAssigns && isAssignmentRaw(raw, aname, avalRaw)) {
                std::vector<std::string> vals;
                std::string error;
                if (!expandWord(avalRaw, false, vals, error)) {
                    writeRaw(errorText(error));
                    setLastError(error);
                    lastStatus = 1;
                    return 1;
                }
                assigns[aname] = vals.empty() ? std::string() : vals[0];
                continue;
            }
            collectingAssigns = false;
            std::vector<std::string> ex;
            std::string error;
            if (!expandWord(raw, true, ex, error)) {
                writeRaw(errorText(error));
                setLastError(error);
                lastStatus = 1;
                return 1;
            }
            for (auto& e : ex) args.push_back(std::move(e));
        }
        // 2. Determine stdin.
        bool hasInput = false;
        std::string stageInput;
        if (!st.inFile.empty()) {
            std::vector<std::string> f;
            std::string error;
            if (!expandWord(st.inFile, false, f, error) || f.size() != 1) {
                std::string msg = error.empty() ? "ambiguous input redirection" : error;
                writeRaw(errorText(msg));
                setLastError(msg);
                lastStatus = 1;
                return 1;
            }
            std::string ferr;
            if (!readFileBytes(ocl::resolvePath(cwd, f[0]), stageInput, ferr)) {
                writeRaw(errorText(ferr));
                setLastError(ferr);
                lastStatus = 1;
                return 1;
            }
            hasInput = true;
        } else if (idx > 0) {
            hasInput = true;
            stageInput = prevOut;
        } else if (input) {
            hasInput = true;
            stageInput = *input;
        }
        // 3. Assignment-only stage: persist variables.
        if (args.empty()) {
            for (const auto& kv : assigns) setVar(kv.first, kv.second);
            status = 0;
            if (idx < lastIdx) prevOut.clear();
            lastStatus = status;
            continue;
        }
        // 4. Resolve redirection targets.
        auto target = [&](const std::string& raw, std::string& abs, bool& ok) {
            ok = true;
            std::vector<std::string> f;
            std::string error;
            if (!expandWord(raw, false, f, error) || f.size() != 1) {
                std::string msg = error.empty() ? "ambiguous redirection target" : error;
                writeRaw(errorText(msg));
                setLastError(msg);
                ok = false;
                return;
            }
            abs = ocl::resolvePath(cwd, f[0]);
        };
        bool hasOut = !st.outFile.empty(), hasErr = !st.errFile.empty();
        std::string outAbs, errAbs;
        bool ok = true;
        if (hasOut) target(st.outFile, outAbs, ok);
        if (ok && hasErr) target(st.errFile, errAbs, ok);
        if (!ok) { lastStatus = 1; return 1; }

        std::string stageOut, stageErr;
        const BuiltinDef* def = findBuiltin(args[0]);
        bool colorOn = color && !capture && idx == lastIdx && !hasOut;
        int stageStatus = 0;
        if (def) {
            Invocation inv{*this, args, stageInput, assigns, colorOn, stageOut, stageErr};
            stageStatus = def->fn(inv);
        } else {
            auto mergedEnv = sortedEnv(assigns);
            bool isLast = idx == lastIdx;
            bool canPassthrough = directExternal && !capture && isLast && !hasInput && !hasOut && !hasErr;
            ExternalRun er;
            if (canPassthrough) {
                std::string perr;
                er = runExternalPassthrough(args, mergedEnv, cwd, perr);
                if (!er.launched) {
                    writeRaw(errorText(perr.empty() ? "failed to start process" : perr));
                    stageErr.clear();
                }
                stageStatus = er.launched ? er.status : 127;
            } else {
                er = runExternalCapture(args, mergedEnv, cwd, hasInput, hasInput ? &stageInput : nullptr, stageOut, stageErr);
                if (!er.launched) {
                    std::string msg = stageErr.empty() ? "failed to start process" : stageErr;
                    writeRaw(errorText(msg));
                    stageErr.clear();
                }
                stageStatus = er.launched ? er.status : 127;
            }
        }
        // 5. stderr routing.
        if (hasErr) {
            std::string werr;
            if (!writeFileBytes(errAbs, stageErr, st.errAppend, werr)) {
                writeRaw(errorText(werr));
                stageStatus = 1;
            }
            stageErr.clear();
        } else if (st.mergeErr) {
            stageOut += stageErr;
            stageErr.clear();
        }
        if (!stageErr.empty()) writeRaw(stageErr);
        // 6. stdout routing.
        if (hasOut) {
            std::string werr;
            if (!writeFileBytes(outAbs, stageOut, st.outAppend, werr)) {
                writeRaw(errorText(werr));
                stageStatus = 1;
            }
            stageOut.clear();
        }
        if (idx < lastIdx) {
            prevOut = std::move(stageOut);
        } else {
            if (capture) {
                if (captured) *captured += stageOut;
            } else if (!stageOut.empty()) {
                writeRaw(stageOut);
            }
        }
        status = stageStatus;
        lastStatus = status;
        if (exitRequested) return status;
    }
    lastStatus = status;
    return status;
}

// ---------------------------------------------------------------------------
// Prompt
// ---------------------------------------------------------------------------

std::string Runtime::prompt() const {
    const Theme& th = theme;
    bool c = color;
    auto P = [&](std::string_view s, const Style& st) { return paint(s, st, c); };
    std::string cwdShown;
    std::string home = homeDirectory();
    if (!home.empty() && istartsWith(cwd, home)) {
        std::string rest = cwd.substr(home.size());
        bool boundary = rest.empty() || rest[0] == '\\' || rest[0] == '/';
        if (boundary) {
            cwdShown = "~" + rest;
            for (char& ch : cwdShown) if (ch == '\\') ch = '/';
        }
    }
    if (cwdShown.empty()) {
        cwdShown = cwd;
        for (char& ch : cwdShown) if (ch == '\\') ch = '/';
    }
    cwdShown = shortenLeft(cwdShown, 36);
    std::string branch = gitBranch(cwd);
    std::string line1 = " " + P("╭─ ", fg(th.accent2, true)) + P("OpenCLI", fg(th.accent, true)) + P(" · ", fg(th.muted)) +
                        P(cwdShown, fg(th.info));
    if (!branch.empty()) line1 += P(" · ", fg(th.muted)) + P("⎇ " + branch, fg(th.success, true));
    std::string line2 = " " + P("╰─", fg(th.accent2, true)) + P("❯ ", fg(th.accent2, true));
    return line1 + "\n" + line2;
}

} // namespace ocl

// ===========================================================================
// C ABI
// ===========================================================================

struct ocl_runtime {
    ocl::Runtime impl;
};

extern "C" {

OPENCLI_API const char* ocl_version(void) { return OPENCLI_VERSION_STRING; }

OPENCLI_API ocl_runtime* ocl_create(void) {
    try {
        return new ocl_runtime();
    } catch (...) {
        return nullptr;
    }
}

OPENCLI_API void ocl_destroy(ocl_runtime* rt) { delete rt; }

OPENCLI_API void ocl_set_output(ocl_runtime* rt, ocl_write_callback callback, void* user_data) {
    if (!rt) return;
    rt->impl.callback = callback;
    rt->impl.callbackUser = user_data;
}

OPENCLI_API void ocl_set_color(ocl_runtime* rt, int enabled) {
    if (rt) rt->impl.color = enabled != 0;
}

OPENCLI_API void ocl_set_width(ocl_runtime* rt, int columns) {
    if (rt) rt->impl.width = ocl::clampInt(columns, 20, 500);
}

OPENCLI_API int ocl_set_theme(ocl_runtime* rt, const char* name) {
    if (!rt || !name || !ocl::themeExists(name)) return 0;
    rt->impl.theme = ocl::themeByName(name);
    return 1;
}

OPENCLI_API const char* ocl_theme_name(ocl_runtime* rt) {
    if (!rt) return "";
    rt->impl.cacheTheme_ = rt->impl.theme.name;
    return rt->impl.cacheTheme_.c_str();
}

OPENCLI_API int ocl_execute(ocl_runtime* rt, const char* source) {
    if (!rt || !source) return 2;
    return rt->impl.execute(source);
}

OPENCLI_API int ocl_execute_file(ocl_runtime* rt, const char* path) {
    if (!rt || !path) return 1;
    return rt->impl.executeFile(path);
}

OPENCLI_API int ocl_should_exit(ocl_runtime* rt) { return rt && rt->impl.exitRequested ? 1 : 0; }
OPENCLI_API int ocl_exit_code(ocl_runtime* rt) { return rt ? rt->impl.exitCode : 0; }
OPENCLI_API void ocl_reset_exit(ocl_runtime* rt) {
    if (!rt) return;
    rt->impl.exitRequested = false;
    rt->impl.exitCode = 0;
}

OPENCLI_API const char* ocl_last_error(ocl_runtime* rt) {
    if (!rt) return "";
    rt->impl.cacheErr_ = rt->impl.lastError;
    return rt->impl.cacheErr_.c_str();
}

OPENCLI_API const char* ocl_get_cwd(ocl_runtime* rt) {
    if (!rt) return "";
    rt->impl.cacheCwd_ = rt->impl.cwd;
    return rt->impl.cacheCwd_.c_str();
}

OPENCLI_API int ocl_set_cwd(ocl_runtime* rt, const char* path) {
    if (!rt || !path) return 0;
    std::string err;
    return rt->impl.changeDirectory(path, err) ? 1 : 0;
}

OPENCLI_API void ocl_set_args(ocl_runtime* rt, int argc, const char* const* argv) {
    if (!rt) return;
    rt->impl.params.clear();
    if (argc > 0 && argv)
        for (int i = 0; i < argc; ++i) rt->impl.params.push_back(argv[i] ? argv[i] : "");
    else rt->impl.params.push_back("ocl");
}

OPENCLI_API void ocl_set_history_file(ocl_runtime* rt, const char* path) {
    if (!rt) return;
    rt->impl.setHistoryFile(path ? path : "");
}

OPENCLI_API int ocl_history_count(ocl_runtime* rt) { return rt ? static_cast<int>(rt->impl.history.size()) : 0; }

OPENCLI_API const char* ocl_history_get(ocl_runtime* rt, int index) {
    if (!rt) return "";
    if (index < 0 || index >= static_cast<int>(rt->impl.history.size())) {
        rt->impl.cacheComplete_.clear();
        return rt->impl.cacheComplete_.c_str();
    }
    rt->impl.cacheComplete_ = rt->impl.history[static_cast<size_t>(index)];
    return rt->impl.cacheComplete_.c_str();
}

OPENCLI_API void ocl_history_add(ocl_runtime* rt, const char* line) {
    if (rt && line) rt->impl.addHistory(line);
}

OPENCLI_API void ocl_history_clear(ocl_runtime* rt) {
    if (rt) rt->impl.clearHistory();
}

OPENCLI_API const char* ocl_complete(ocl_runtime* rt, const char* line, int cursor, int* replace_start, int* replace_end) {
    if (replace_start) *replace_start = 0;
    if (replace_end) *replace_end = 0;
    if (!rt || !line) return "";
    int rs = 0, re = 0;
    rt->impl.cacheComplete_ = rt->impl.completeLine(line, cursor, rs, re);
    if (replace_start) *replace_start = rs;
    if (replace_end) *replace_end = re;
    return rt->impl.cacheComplete_.c_str();
}

OPENCLI_API const char* ocl_prompt(ocl_runtime* rt) {
    if (!rt) return "";
    rt->impl.cachePrompt_ = rt->impl.prompt();
    return rt->impl.cachePrompt_.c_str();
}

OPENCLI_API const char* ocl_builtin_names(ocl_runtime* rt) {
    if (!rt) return "";
    rt->impl.cacheBuiltins_ = rt->impl.builtinNames();
    return rt->impl.cacheBuiltins_.c_str();
}

OPENCLI_API const char* ocl_action_names(ocl_runtime* rt) {
    if (!rt) return "";
    rt->impl.cacheActions_ = rt->impl.actionNames();
    return rt->impl.cacheActions_.c_str();
}

} // extern "C"
