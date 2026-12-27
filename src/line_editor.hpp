#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace ocl {

/*
 * Console line editor for the interactive REPL.
 *
 * It switches the console input handle to raw mode for the duration of a
 * call, supports UTF-8 input (including surrogate pairs), cursor movement,
 * horizontal scrolling on one row, history browsing, Ctrl+R reverse search,
 * Tab completion, clipboard paste, syntax highlighting and live reflow on
 * window resize.
 */
class LineEditor {
public:
    enum class Status { Line, Cancelled, Eof };

    struct Result {
        Status status = Status::Eof;
        std::string line;
    };

    using CompleteFn = std::function<std::string(const std::string& line, int cursor, int& replaceStart, int& replaceEnd)>;
    using HighlightFn = std::function<std::string(const std::string& text)>;

    LineEditor();
    ~LineEditor();

    LineEditor(const LineEditor&) = delete;
    LineEditor& operator=(const LineEditor&) = delete;

    void setCompletion(CompleteFn fn) { complete_ = std::move(fn); }
    void setHighlighter(HighlightFn fn) { highlight_ = std::move(fn); }

    /* History entries for Up/Down; new lines are appended via addHistory(). */
    void seedHistory(const std::vector<std::string>& entries);
    void addHistory(const std::string& line);

    /* Reads one line. `prompt` may contain ANSI escapes and at most two rows. */
    Result readLine(const std::string& prompt);

    /* Width of the console window in columns (cached, refreshed on resize). */
    int columns() const { return width_; }

private:
    bool setup();
    void restore();

    void refreshSize();
    void writeOut(std::string_view utf8);
    void writePrompt();
    void render(bool newlineAfter);

    size_t prevBoundary(size_t pos) const;
    size_t nextBoundary(size_t pos) const;
    void insertText(const std::string& text);

    void handleCompletion();
    void handleReverseSearch();

    CompleteFn complete_;
    HighlightFn highlight_;

    std::string prompt_;
    std::string promptLastRow_;
    int promptWidth_ = 2;

    std::string buffer_;
    size_t cursor_ = 0;
    size_t viewStart_ = 0;

    std::vector<std::string> localHistory_;
    int historyPos_ = -1;
    std::string savedDraft_;

    bool rawActive_ = false;
    HANDLE hIn_ = nullptr;
    HANDLE hOut_ = nullptr;
    DWORD savedInMode_ = 0;
    DWORD savedOutMode_ = 0;
    int width_ = 80;
    wchar_t pendingHighSurrogate_ = 0;
    bool running_ = false;
};

} // namespace ocl
