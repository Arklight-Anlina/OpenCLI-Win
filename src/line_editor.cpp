#include "line_editor.hpp"

#include "utf8.hpp"

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <string>

namespace ocl {

namespace {

const std::string kClearLine = "\r\x1b[K";

bool isCtrl(DWORD state) { return (state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0; }
bool isAlt(DWORD state) { return (state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0; }

/* Replace LF with CRLF so VT output mode moves the caret to column 0. */
std::string crlf(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\n') out += "\r\n";
        else if (c != '\r') out.push_back(c);
    }
    return out;
}

std::string commonPrefix(const std::vector<std::string>& items) {
    if (items.empty()) return {};
    std::string p = items[0];
    for (size_t k = 1; k < items.size() && !p.empty(); ++k) {
        size_t n = std::min(p.size(), items[k].size());
        size_t i = 0;
        while (i < n && p[i] == items[k][i]) ++i;
        p.resize(i);
    }
    return p;
}

} // namespace

LineEditor::LineEditor() = default;
LineEditor::~LineEditor() { restore(); }

void LineEditor::seedHistory(const std::vector<std::string>& entries) { localHistory_ = entries; }

void LineEditor::addHistory(const std::string& line) {
    std::string t = trim(line);
    if (t.empty()) return;
    if (!localHistory_.empty() && localHistory_.back() == line) return;
    localHistory_.push_back(line);
    if (localHistory_.size() > 1000) localHistory_.erase(localHistory_.begin());
}

bool LineEditor::setup() {
    hIn_ = GetStdHandle(STD_INPUT_HANDLE);
    hOut_ = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hIn_ == INVALID_HANDLE_VALUE || hOut_ == INVALID_HANDLE_VALUE || hIn_ == nullptr || hOut_ == nullptr) return false;
    if (!GetConsoleMode(hIn_, &savedInMode_)) return false;
    if (!GetConsoleMode(hOut_, &savedOutMode_)) return false;
    DWORD inMode = savedInMode_;
    inMode &= ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT | ENABLE_MOUSE_INPUT | ENABLE_QUICK_EDIT_MODE);
    inMode |= ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS;
    if (!SetConsoleMode(hIn_, inMode)) return false;
    DWORD outMode = savedOutMode_ | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT;
    SetConsoleMode(hOut_, outMode);
    rawActive_ = true;
    refreshSize();
    return true;
}

void LineEditor::restore() {
    if (!rawActive_) return;
    SetConsoleMode(hIn_, savedInMode_);
    rawActive_ = false;
}

void LineEditor::refreshSize() {
    CONSOLE_SCREEN_BUFFER_INFO csbi{};
    if (GetConsoleScreenBufferInfo(hOut_, &csbi)) {
        int w = csbi.srWindow.Right - csbi.srWindow.Left + 1;
        if (w > 0) width_ = w;
    }
}

void LineEditor::writeOut(std::string_view utf8) {
    if (utf8.empty()) return;
    DWORD written = 0;
    WriteFile(hOut_, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

void LineEditor::writePrompt() {
    std::string out = crlf(prompt_);
    writeOut(out);
}

size_t LineEditor::prevBoundary(size_t pos) const {
    if (pos == 0) return 0;
    --pos;
    while (pos > 0 && (static_cast<unsigned char>(buffer_[pos]) & 0xC0) == 0x80) --pos;
    return pos;
}

size_t LineEditor::nextBoundary(size_t pos) const {
    if (pos >= buffer_.size()) return buffer_.size();
    size_t i = pos + 1;
    while (i < buffer_.size() && (static_cast<unsigned char>(buffer_[i]) & 0xC0) == 0x80) ++i;
    return i;
}

void LineEditor::insertText(const std::string& text) {
    if (text.empty()) return;
    buffer_.insert(cursor_, text);
    cursor_ += text.size();
}

void LineEditor::render(bool newlineAfter) {
    int avgW = width_ > 0 ? width_ : 80;
    int avail = std::max(8, avgW - promptWidth_ - 1);
    if (viewStart_ > buffer_.size() || (viewStart_ > 0 && (static_cast<unsigned char>(buffer_[viewStart_]) & 0xC0) == 0x80))
        viewStart_ = 0;
    if (cursor_ < viewStart_) viewStart_ = cursor_;
    // Cursor column relative to viewStart_.
    auto colOf = [&](size_t from, size_t to) -> int {
        if (to <= from) return 0;
        return displayWidth(std::string_view(buffer_).substr(from, to - from));
    };
    int cursorCol = colOf(viewStart_, cursor_);
    while (cursorCol > avail && viewStart_ < cursor_) {
        viewStart_ = nextBoundary(viewStart_);
        cursorCol = colOf(viewStart_, cursor_);
    }
    // Determine the visible end by display width.
    size_t end = viewStart_;
    int used = 0;
    while (end < buffer_.size()) {
        size_t next = nextBoundary(end);
        int w = displayWidth(std::string_view(buffer_).substr(end, next - end));
        if (used + w > avail) break;
        used += w;
        end = next;
    }
    std::string visible = buffer_.substr(viewStart_, end - viewStart_);
    std::string shown = highlight_ ? highlight_(visible) : visible;
    std::string out = kClearLine;
    out += promptLastRow_;
    out += shown;
    out += "\x1b[K";
    if (newlineAfter) {
        out += "\r\n";
    } else {
        int col = promptWidth_ + cursorCol + 1;
        out += "\x1b[" + std::to_string(col) + "G";
    }
    writeOut(out);
}

LineEditor::Result LineEditor::readLine(const std::string& prompt) {
    Result res;
    if (!setup()) {
        // Non-console fallback (pipes): plain line input.
        std::string line;
        if (!std::getline(std::cin, line)) { res.status = Status::Eof; return res; }
        if (!line.empty() && line.back() == '\r') line.pop_back();
        res.status = Status::Line;
        res.line = line;
        return res;
    }
    prompt_ = prompt;
    size_t nl = prompt_.rfind('\n');
    promptLastRow_ = nl == std::string::npos ? prompt_ : prompt_.substr(nl + 1);
    promptWidth_ = displayWidth(stripAnsi(promptLastRow_));
    buffer_.clear();
    cursor_ = 0;
    viewStart_ = 0;
    historyPos_ = -1;
    savedDraft_.clear();
    pendingHighSurrogate_ = 0;
    running_ = true;

    writePrompt();
    render(false);

    auto finish = [&](Status st) -> Result {
        restore();
        running_ = false;
        Result r;
        r.status = st;
        r.line = buffer_;
        return r;
    };

    INPUT_RECORD recs[64];
    while (running_) {
        DWORD count = 0;
        if (!ReadConsoleInputW(hIn_, recs, 64, &count)) {
            writeOut("\r\n");
            return finish(Status::Eof);
        }
        for (DWORD r = 0; r < count && running_; ++r) {
            const INPUT_RECORD& rec = recs[r];
            if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) {
                refreshSize();
                render(false);
                continue;
            }
            if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;
            const KEY_EVENT_RECORD& ke = rec.Event.KeyEvent;
            WORD vk = ke.wVirtualKeyCode;
            wchar_t ch = ke.uChar.UnicodeChar;
            bool ctrl = isCtrl(ke.dwControlKeyState);
            bool alt = isAlt(ke.dwControlKeyState);

            // Navigation and editing keys.
            switch (vk) {
            case VK_RETURN:
                if (alt) {
                    // Alt+Enter inserts a line break (shown as a space in the single-row editor).
                    insertText(" ");
                    render(false);
                    continue;
                }
                render(true);
                return finish(Status::Line);
            case VK_BACK:
                if (cursor_ > 0) {
                    size_t p = prevBoundary(cursor_);
                    buffer_.erase(p, cursor_ - p);
                    cursor_ = p;
                    if (viewStart_ > cursor_) viewStart_ = cursor_;
                    render(false);
                }
                continue;
            case VK_DELETE:
                if (cursor_ < buffer_.size()) {
                    size_t n = nextBoundary(cursor_);
                    buffer_.erase(cursor_, n - cursor_);
                    render(false);
                }
                continue;
            case VK_LEFT:
                if (cursor_ > 0) { cursor_ = prevBoundary(cursor_); render(false); }
                continue;
            case VK_RIGHT:
                if (cursor_ < buffer_.size()) { cursor_ = nextBoundary(cursor_); render(false); }
                continue;
            case VK_HOME:
                cursor_ = 0;
                viewStart_ = 0;
                render(false);
                continue;
            case VK_END:
                cursor_ = buffer_.size();
                render(false);
                continue;
            case VK_UP:
                if (!localHistory_.empty()) {
                    if (historyPos_ == -1) {
                        savedDraft_ = buffer_;
                        historyPos_ = static_cast<int>(localHistory_.size()) - 1;
                    } else if (historyPos_ > 0) --historyPos_;
                    buffer_ = localHistory_[static_cast<size_t>(historyPos_)];
                    cursor_ = buffer_.size();
                    viewStart_ = 0;
                    render(false);
                }
                continue;
            case VK_DOWN:
                if (historyPos_ != -1) {
                    if (historyPos_ + 1 < static_cast<int>(localHistory_.size())) {
                        ++historyPos_;
                        buffer_ = localHistory_[static_cast<size_t>(historyPos_)];
                    } else {
                        historyPos_ = -1;
                        buffer_ = savedDraft_;
                    }
                    cursor_ = buffer_.size();
                    viewStart_ = 0;
                    render(false);
                }
                continue;
            case VK_TAB:
                handleCompletion();
                render(false);
                continue;
            case VK_ESCAPE:
                if (ctrl) {
                    // Alt+Esc / Ctrl+Esc: clear the line.
                    buffer_.clear(); cursor_ = 0; viewStart_ = 0; historyPos_ = -1;
                    render(false);
                }
                continue;
            default:
                break;
            }

            if (ctrl && !alt) {
                switch (vk) {
                case 'A': cursor_ = 0; viewStart_ = 0; render(false); continue;
                case 'E': cursor_ = buffer_.size(); render(false); continue;
                case 'B': if (cursor_ > 0) { cursor_ = prevBoundary(cursor_); render(false); } continue;
                case 'F': if (cursor_ < buffer_.size()) { cursor_ = nextBoundary(cursor_); render(false); } continue;
                case 'D':
                    if (buffer_.empty()) { writeOut("\r\n"); return finish(Status::Eof); }
                    if (cursor_ < buffer_.size()) {
                        size_t n = nextBoundary(cursor_);
                        buffer_.erase(cursor_, n - cursor_);
                        render(false);
                    }
                    continue;
                case 'C':
                    writeOut("\r\n");
                    return finish(Status::Cancelled);
                case 'L':
                    writeOut("\x1b[2J\x1b[H");
                    writePrompt();
                    render(false);
                    continue;
                case 'U':
                    buffer_.erase(0, cursor_);
                    cursor_ = 0;
                    viewStart_ = 0;
                    render(false);
                    continue;
                case 'K':
                    buffer_.erase(cursor_);
                    render(false);
                    continue;
                case 'W': {
                    size_t p = cursor_;
                    while (p > 0) {
                        size_t q = prevBoundary(p);
                        if (!std::isspace(static_cast<unsigned char>(buffer_[q]))) break;
                        p = q;
                    }
                    while (p > 0) {
                        size_t q = prevBoundary(p);
                        if (std::isspace(static_cast<unsigned char>(buffer_[q]))) break;
                        p = q;
                    }
                    buffer_.erase(p, cursor_ - p);
                    cursor_ = p;
                    if (viewStart_ > cursor_) viewStart_ = cursor_;
                    render(false);
                    continue;
                }
                case 'V': {
                    if (OpenClipboard(nullptr)) {
                        HANDLE data = GetClipboardData(CF_UNICODETEXT);
                        std::string text;
                        if (data) {
                            const wchar_t* w = static_cast<const wchar_t*>(GlobalLock(data));
                            if (w) {
                                text = toUtf8(w);
                                GlobalUnlock(data);
                            }
                        }
                        CloseClipboard();
                        std::string clean;
                        for (char c : text) {
                            if (c == '\r') continue;
                            if (c == '\n') clean.push_back(' ');
                            else clean.push_back(c);
                        }
                        insertText(clean);
                        render(false);
                    }
                    continue;
                }
                case 'R':
                    handleReverseSearch();
                    continue;
                default:
                    continue;
                }
            }

            // Printable characters (handles UTF-16 surrogate pairs).
            if (ch >= 32 && ch != 127) {
                uint32_t cp = static_cast<uint32_t>(ch);
                if (pendingHighSurrogate_ != 0) {
                    if (ch >= 0xDC00 && ch <= 0xDFFF) {
                        cp = 0x10000 + ((static_cast<uint32_t>(pendingHighSurrogate_) - 0xD800) << 10) +
                             (static_cast<uint32_t>(ch) - 0xDC00);
                        pendingHighSurrogate_ = 0;
                    } else {
                        pendingHighSurrogate_ = 0;
                        continue;
                    }
                } else if (ch >= 0xD800 && ch <= 0xDBFF) {
                    pendingHighSurrogate_ = ch;
                    continue;
                } else if (ch >= 0xDC00 && ch <= 0xDFFF) {
                    continue;
                }
                std::string u;
                appendUtf8(u, cp);
                insertText(u);
                historyPos_ = -1;
                render(false);
            }
        }
    }
    return finish(Status::Eof);
}

void LineEditor::handleCompletion() {
    if (!complete_) return;
    int rs = 0, re = 0;
    std::string raw = complete_(buffer_, static_cast<int>(cursor_), rs, re);
    if (raw.empty()) return;
    std::vector<std::string> cands;
    size_t start = 0;
    while (start <= raw.size()) {
        size_t nl = raw.find('\n', start);
        std::string c = nl == std::string::npos ? raw.substr(start) : raw.substr(start, nl - start);
        if (!c.empty()) cands.push_back(c);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (cands.empty()) return;
    // Clamp byte offsets to the buffer and snap to code point boundaries.
    rs = clampInt(rs, 0, static_cast<int>(buffer_.size()));
    re = clampInt(re, rs, static_cast<int>(buffer_.size()));
    size_t a = static_cast<size_t>(rs), b = static_cast<size_t>(re);
    while (a > 0 && (static_cast<unsigned char>(buffer_[a]) & 0xC0) == 0x80) --a;
    while (b > 0 && b < buffer_.size() && (static_cast<unsigned char>(buffer_[b]) & 0xC0) == 0x80) --b;

    auto applyReplacement = [&](const std::string& token) {
        buffer_.replace(a, b - a, token);
        cursor_ = a + token.size();
        viewStart_ = 0;
    };

    if (cands.size() == 1) {
        std::string token = cands[0];
        bool dir = !token.empty() && (token.back() == '/' || token.back() == '\\');
        bool alreadySpaced = cursor_ < buffer_.size() && buffer_[cursor_] == ' ';
        if (!dir && !alreadySpaced) token.push_back(' ');
        applyReplacement(token);
        return;
    }
    std::string prefix = commonPrefix(cands);
    std::string current = buffer_.substr(a, b - a);
    if (prefix.size() > current.size() && startsWith(prefix, current)) {
        applyReplacement(prefix);
        return;
    }
    // Show all candidates in a grid below, then re-render the input row.
    int maxW = 0;
    for (const auto& c : cands) maxW = std::max(maxW, displayWidth(c));
    int cw = maxW + 2;
    int cols = std::max(1, width_ / std::max(1, cw));
    int rows = (static_cast<int>(cands.size()) + cols - 1) / cols;
    std::string out = "\r\x1b[K\r\n";
    for (int r = 0; r < rows; ++r) {
        std::string row;
        for (int c = 0; c < cols; ++c) {
            size_t idx = static_cast<size_t>(c * rows + r);
            if (idx >= cands.size()) continue;
            row += cands[idx];
            if (c + 1 < cols && static_cast<size_t>((c + 1) * rows + r) < cands.size()) {
                int pad = cw - displayWidth(cands[idx]);
                if (pad > 0) row.append(static_cast<size_t>(pad), ' ');
            }
        }
        out += row + "\r\n";
    }
    writeOut(out);
}

void LineEditor::handleReverseSearch() {
    std::string query;
    int match = -1;
    int searchFrom = static_cast<int>(localHistory_.size()) - 1;
    std::string original = buffer_;
    size_t originalCursor = cursor_;

    auto findMatch = [&]() {
        match = -1;
        std::string lq = toLowerAscii(query);
        for (int i = searchFrom; i >= 0; --i) {
            if (query.empty() || toLowerAscii(localHistory_[static_cast<size_t>(i)]).find(lq) != std::string::npos) {
                match = i;
                break;
            }
        }
    };
    auto draw = [&]() {
        std::string display = "\r\x1b[K(reverse-i-search)`" + query + "': ";
        std::string shown = match >= 0 ? localHistory_[static_cast<size_t>(match)] : std::string();
        int used = displayWidth(display);
        int room = std::max(0, width_ - used - 1);
        display += truncateAnsi(shown, room, "");
        display += "\x1b[K";
        writeOut(display);
    };

    findMatch();
    draw();

    INPUT_RECORD recs[16];
    while (true) {
        DWORD count = 0;
        if (!ReadConsoleInputW(hIn_, recs, 16, &count)) break;
        bool done = false;
        for (DWORD r = 0; r < count && !done; ++r) {
            const INPUT_RECORD& rec = recs[r];
            if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;
            const KEY_EVENT_RECORD& ke = rec.Event.KeyEvent;
            wchar_t ch = ke.uChar.UnicodeChar;
            WORD vk = ke.wVirtualKeyCode;
            bool ctrl = isCtrl(ke.dwControlKeyState);
            if (vk == VK_RETURN) {
                if (match >= 0) {
                    buffer_ = localHistory_[static_cast<size_t>(match)];
                    cursor_ = buffer_.size();
                    viewStart_ = 0;
                } else {
                    buffer_ = original;
                    cursor_ = std::min(originalCursor, buffer_.size());
                }
                done = true;
            } else if (vk == VK_ESCAPE || (ctrl && vk == 'C') || (ctrl && vk == 'G')) {
                buffer_ = original;
                cursor_ = std::min(originalCursor, buffer_.size());
                done = true;
            } else if (vk == VK_BACK) {
                if (!query.empty()) {
                    size_t p = query.size() - 1;
                    while (p > 0 && (static_cast<unsigned char>(query[p]) & 0xC0) == 0x80) --p;
                    query.erase(p);
                    searchFrom = static_cast<int>(localHistory_.size()) - 1;
                    findMatch();
                    draw();
                }
            } else if (ctrl && vk == 'R') {
                if (match >= 0) searchFrom = match - 1;
                findMatch();
                draw();
            } else if (ch >= 32 && ch != 127) {
                std::string u;
                appendUtf8(u, static_cast<uint32_t>(ch));
                query += u;
                searchFrom = static_cast<int>(localHistory_.size()) - 1;
                findMatch();
                draw();
            }
        }
        if (done) break;
    }
    render(false);
}

} // namespace ocl
