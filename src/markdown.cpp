#include "markdown.hpp"

#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <functional>
#include <set>
#include <sstream>
#include <unordered_map>

namespace ocl {

namespace {

struct Span {
    std::string text;
    Style style;
};

using Spans = std::vector<Span>;

bool sameStyle(const Style& a, const Style& b) {
    return a.hasFg == b.hasFg && (!a.hasFg || (a.fg.r == b.fg.r && a.fg.g == b.fg.g && a.fg.b == b.fg.b)) &&
           a.bold == b.bold && a.dim == b.dim && a.italic == b.italic && a.underline == b.underline &&
           a.strike == b.strike;
}

void addSpan(Spans& out, std::string text, const Style& style) {
    if (text.empty()) return;
    if (!out.empty() && sameStyle(out.back().style, style)) out.back().text += text;
    else out.push_back({std::move(text), style});
}

std::string spaces(int n) {
    return n > 0 ? std::string(static_cast<size_t>(n), ' ') : std::string();
}

std::string repeat(std::string_view s, int n) {
    std::string out;
    for (int i = 0; i < n; ++i) out += s;
    return out;
}

int leadingSpaces(std::string_view s) {
    int n = 0;
    while (n < static_cast<int>(s.size()) && s[static_cast<size_t>(n)] == ' ') ++n;
    return n;
}

bool isBlank(std::string_view s) {
    return trim(s).empty();
}

std::string paintSpans(const Spans& spans, bool color) {
    std::string out;
    for (const auto& sp : spans) out += paint(sp.text, sp.style, color);
    return out;
}

// ---------------------------------------------------------------------------
// Inline Markdown
// ---------------------------------------------------------------------------

class InlineParser {
public:
    InlineParser(const Theme& theme, bool color) : theme_(theme), color_(color) {}

    Spans parse(std::string_view src, Style base, int depth = 0) {
        Spans out;
        if (depth > 24) { addSpan(out, std::string(src), base); return out; }
        size_t i = 0;
        auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        while (i < src.size()) {
            char c = src[i];
            if (c == '\n') {
                addSpan(out, "\n", Style{});
                ++i;
                while (i < src.size() && (src[i] == ' ' || src[i] == '\t')) ++i;
                continue;
            }
            if (c == ' ' || c == '\t' || c == '\r') {
                bool prevSpace = !out.empty() && (out.back().text.empty() || out.back().text.back() == ' ' ||
                                                  out.back().text.back() == '\n');
                if (!prevSpace) addSpan(out, " ", Style{});
                ++i;
                continue;
            }
            if (c == '\\' && i + 1 < src.size() && std::ispunct(static_cast<unsigned char>(src[i + 1]))) {
                addSpan(out, std::string(1, src[i + 1]), base);
                i += 2;
                continue;
            }
            if (c == '`') {
                size_t run = 1;
                while (i + run < src.size() && src[i + run] == '`') ++run;
                size_t close = src.find(std::string(run, '`'), i + run);
                if (close != std::string_view::npos) {
                    std::string code(src.substr(i + run, close - (i + run)));
                    if (code.size() >= 2 && code.front() == ' ' && code.back() == ' ' &&
                        code.find_first_not_of(' ') != std::string::npos) {
                        code = code.substr(1, code.size() - 2);
                    }
                    Style s = base;
                    s.hasFg = true;
                    s.fg = theme_.code;
                    addSpan(out, code, s);
                    i = close + run;
                    continue;
                }
            }
            if (c == '!' && i + 1 < src.size() && src[i + 1] == '[') {
                size_t rb = src.find(']', i + 2);
                if (rb != std::string_view::npos && rb + 1 < src.size() && src[rb + 1] == '(') {
                    size_t rp = src.find(')', rb + 2);
                    if (rp != std::string_view::npos) {
                        std::string alt(src.substr(i + 2, rb - i - 2));
                        std::string url = trim(src.substr(rb + 2, rp - rb - 2));
                        auto sp = url.find(' ');
                        if (sp != std::string::npos) url = url.substr(0, sp);
                        Style ps = base;
                        ps.hasFg = true;
                        ps.fg = theme_.success;
                        ps.bold = true;
                        addSpan(out, color_ ? "🖼 " : "image: ", ps);
                        Style altStyle = base;
                        altStyle.underline = true;
                        altStyle.hasFg = true;
                        altStyle.fg = theme_.accent;
                        auto inner = parse(alt, altStyle, depth + 1);
                        for (auto& s : inner) addSpan(out, s.text, s.style);
                        if (!url.empty()) {
                            Style us = base;
                            us.hasFg = true;
                            us.fg = theme_.muted;
                            us.dim = true;
                            addSpan(out, " (" + url + ")", us);
                        }
                        i = rp + 1;
                        continue;
                    }
                }
            }
            if (c == '[') {
                size_t rb = src.find(']', i + 1);
                if (rb != std::string_view::npos && rb + 1 < src.size() && src[rb + 1] == '(') {
                    size_t rp = src.find(')', rb + 2);
                    if (rp != std::string_view::npos) {
                        std::string label(src.substr(i + 1, rb - i - 1));
                        std::string url = trim(src.substr(rb + 2, rp - rb - 2));
                        auto sp = url.find(' ');
                        if (sp != std::string::npos) url = url.substr(0, sp);
                        Style ls = base;
                        ls.hasFg = true;
                        ls.fg = theme_.accent;
                        ls.underline = true;
                        auto inner = parse(label, ls, depth + 1);
                        for (auto& s : inner) addSpan(out, s.text, s.style);
                        if (!url.empty() && url != label) {
                            Style us = base;
                            us.hasFg = true;
                            us.fg = theme_.muted;
                            us.dim = true;
                            addSpan(out, " (" + url + ")", us);
                        }
                        i = rp + 1;
                        continue;
                    }
                }
            }
            if (c == '<') {
                size_t gt = src.find('>', i + 1);
                if (gt != std::string_view::npos && gt - i <= 300) {
                    std::string inner(src.substr(i + 1, gt - i - 1));
                    std::string low = toLowerAscii(inner);
                    if (low == "br" || low == "br/") {
                        addSpan(out, "\n", Style{});
                        i = gt + 1;
                        while (i < src.size() && isSpace(src[i])) ++i;
                        continue;
                    }
                    if (startsWith(low, "http://") || startsWith(low, "https://") || startsWith(low, "mailto:") ||
                        (inner.find('@') != std::string::npos && inner.find(' ') == std::string::npos)) {
                        Style a = base;
                        a.hasFg = true;
                        a.fg = theme_.accent;
                        a.underline = true;
                        addSpan(out, inner, a);
                        i = gt + 1;
                        continue;
                    }
                }
            }
            if (c == '&') {
                size_t semi = src.find(';', i + 1);
                if (semi != std::string_view::npos && semi - i <= 9) {
                    std::string ent(src.substr(i + 1, semi - i - 1));
                    std::string rep;
                    if (ent == "amp") rep = "&";
                    else if (ent == "lt") rep = "<";
                    else if (ent == "gt") rep = ">";
                    else if (ent == "quot") rep = "\"";
                    else if (ent == "apos" || ent == "#39") rep = "'";
                    else if (ent == "nbsp") rep = " ";
                    else if (ent == "copy") rep = "©";
                    if (!rep.empty()) {
                        addSpan(out, rep, base);
                        i = semi + 1;
                        continue;
                    }
                }
            }
            // Emphasis / strong / strike delimiters.
            bool prevAlnum = i > 0 && std::isalnum(static_cast<unsigned char>(src[i - 1]));
            auto tryDelim = [&](std::string_view delim, Style add, bool underscoreRule) -> bool {
                if (i + delim.size() >= src.size() || src.substr(i, delim.size()) != delim) return false;
                if (underscoreRule && prevAlnum) return false;
                if (i + delim.size() >= src.size() || isSpace(src[i + delim.size()])) return false;
                size_t pos = i + delim.size();
                while (true) {
                    pos = src.find(delim, pos);
                    if (pos == std::string_view::npos) return false;
                    if (pos > i + delim.size() && !isSpace(src[pos - 1])) {
                        if (underscoreRule && pos + delim.size() < src.size() &&
                            std::isalnum(static_cast<unsigned char>(src[pos + delim.size()])))
                        {
                            pos += 1;
                            continue;
                        }
                        break;
                    }
                    pos += 1;
                }
                Style innerStyle = base | add;
                auto inner = parse(src.substr(i + delim.size(), pos - i - delim.size()), innerStyle, depth + 1);
                for (auto& s : inner) addSpan(out, s.text, s.style);
                i = pos + delim.size();
                return true;
            };
            if (c == '*') {
                Style bi; bi.bold = true; bi.italic = true;
                Style b; b.bold = true;
                Style it; it.italic = true;
                if (tryDelim("***", bi, false)) continue;
                if (tryDelim("**", b, false)) continue;
                if (tryDelim("*", it, false)) continue;
            }
            if (c == '_') {
                Style bi; bi.bold = true; bi.italic = true;
                Style b; b.bold = true;
                Style it; it.italic = true;
                if (tryDelim("___", bi, true)) continue;
                if (tryDelim("__", b, true)) continue;
                if (tryDelim("_", it, true)) continue;
            }
            if (c == '~') {
                Style s; s.strike = true;
                if (tryDelim("~~", s, false)) continue;
            }
            addSpan(out, std::string(1, c), base);
            ++i;
        }
        return out;
    }

private:
    const Theme& theme_;
    bool color_;
};

// ---------------------------------------------------------------------------
// Wrapping of styled spans
// ---------------------------------------------------------------------------

struct Glyph {
    uint32_t cp;
    Style style;
    int width;
};

struct Unit {
    enum Kind { Space, Word, Wide, HardBreak } kind;
    std::vector<Glyph> glyphs;
    int width = 0;
};

std::vector<Unit> makeUnits(const Spans& spans) {
    std::vector<Unit> units;
    Unit word;
    bool spacePending = false;
    auto flushWord = [&]() {
        if (!word.glyphs.empty()) {
            units.push_back(std::move(word));
            word = Unit{};
            word.kind = Unit::Word;
        }
    };
    auto flushSpace = [&]() {
        if (spacePending) {
            flushWord();
            Unit sp;
            sp.kind = Unit::Space;
            sp.glyphs.push_back({' ', Style{}, 1});
            sp.width = 1;
            units.push_back(std::move(sp));
            spacePending = false;
        }
    };
    word.kind = Unit::Word;
    for (const auto& span : spans) {
        size_t i = 0;
        while (i < span.text.size()) {
            uint32_t cp = nextCodepoint(span.text, i);
            if (cp == '\n') {
                flushSpace();
                flushWord();
                Unit hb;
                hb.kind = Unit::HardBreak;
                units.push_back(std::move(hb));
                continue;
            }
            if (cp == ' ' || cp == '\t' || cp == '\r') {
                spacePending = true;
                continue;
            }
            flushSpace();
            int w = codepointWidth(cp);
            if (w >= 2) {
                flushWord();
                Unit u;
                u.kind = Unit::Wide;
                u.width = w;
                u.glyphs.push_back({cp, span.style, w});
                units.push_back(std::move(u));
            } else {
                word.glyphs.push_back({cp, span.style, w});
                word.width += w;
            }
        }
    }
    flushSpace();
    flushWord();
    return units;
}

std::vector<Spans> wrapSpans(const Spans& spans, int firstAvail, int restAvail) {
    firstAvail = std::max(1, firstAvail);
    restAvail = std::max(1, restAvail);
    auto units = makeUnits(spans);
    std::vector<std::vector<Glyph>> lines;
    std::vector<Glyph> line;
    int lineW = 0;
    bool pendingSpace = false;

    auto avail = [&]() { return lines.empty() ? firstAvail : restAvail; };
    auto emit = [&]() {
        lines.push_back(line);
        line.clear();
        lineW = 0;
        pendingSpace = false;
    };
    auto addGlyph = [&](const Glyph& g) {
        line.push_back(g);
        lineW += g.width;
    };

    if (units.empty()) return {Spans{}};

    for (const auto& u : units) {
        if (u.kind == Unit::HardBreak) {
            emit();
            continue;
        }
        if (u.kind == Unit::Space) {
            if (!line.empty()) pendingSpace = true;
            continue;
        }
        int sp = (pendingSpace && !line.empty()) ? 1 : 0;
        int av = avail();
        if (lineW + sp + u.width <= av) {
            if (sp) addGlyph({' ', Style{}, 1});
            for (const auto& g : u.glyphs) addGlyph(g);
            pendingSpace = false;
            continue;
        }
        if (u.kind == Unit::Wide) {
            if (!line.empty()) emit();
            addGlyph(u.glyphs[0]);
            pendingSpace = false;
            continue;
        }
        // Word that does not fit with the pending space.
        if (!line.empty()) emit();
        av = avail();
        if (u.width <= av) {
            for (const auto& g : u.glyphs) addGlyph(g);
        } else {
            for (const auto& g : u.glyphs) {
                if (lineW + g.width > avail() && !line.empty()) emit();
                addGlyph(g);
            }
        }
        pendingSpace = false;
    }
    if (!line.empty()) emit();
    if (lines.empty()) lines.push_back({});

    std::vector<Spans> out;
    for (const auto& gl : lines) {
        Spans sp;
        for (const auto& g : gl) {
            std::string t;
            appendUtf8(t, g.cp);
            addSpan(sp, t, g.style);
        }
        out.push_back(std::move(sp));
    }
    return out;
}

std::string padAnsi(std::string_view s, int width, int align) {
    int w = displayWidth(s);
    int diff = std::max(0, width - w);
    if (align == 1) return spaces(diff / 2) + std::string(s) + spaces(diff - diff / 2);
    if (align == 2) return spaces(diff) + std::string(s);
    return std::string(s) + spaces(diff);
}

// ---------------------------------------------------------------------------
// Code highlighting
// ---------------------------------------------------------------------------

const std::set<std::string>& keywordsFor(const std::string& lang) {
    static const std::set<std::string> cpp = {
        "alignas","alignof","auto","bool","break","case","catch","char","class","const","constexpr","continue",
        "decltype","default","delete","do","double","else","enum","explicit","export","extern","false","float",
        "for","friend","goto","if","inline","int","long","namespace","new","noexcept","nullptr","operator",
        "private","protected","public","return","short","signed","sizeof","static","struct","switch","template",
        "this","throw","true","try","typedef","typename","union","unsigned","using","virtual","void","volatile",
        "while","size_t","std","string","vector","override","final"};
    static const std::set<std::string> py = {
        "and","as","assert","async","await","break","class","continue","def","del","elif","else","except","False",
        "finally","for","from","global","if","import","in","is","lambda","None","nonlocal","not","or","pass",
        "raise","return","True","try","while","with","yield","match","case","self"};
    static const std::set<std::string> js = {
        "async","await","break","case","catch","class","const","continue","debugger","default","delete","do",
        "else","export","extends","false","finally","for","from","function","if","import","in","instanceof","let",
        "new","null","of","return","static","super","switch","this","throw","true","try","typeof","undefined",
        "var","void","while","with","yield","interface","type","enum","implements","private","public","readonly"};
    static const std::set<std::string> sh = {
        "if","then","else","elif","fi","for","while","until","do","done","case","esac","in","function","select",
        "time","export","local","readonly","return","exit","break","continue","echo","cd"};
    static const std::set<std::string> rust = {
        "as","async","await","break","const","continue","crate","dyn","else","enum","extern","false","fn","for",
        "if","impl","in","let","loop","match","mod","move","mut","pub","ref","return","self","Self","static",
        "struct","super","trait","true","type","unsafe","use","where","while"};
    static const std::set<std::string> go = {
        "break","case","chan","const","continue","default","defer","else","fallthrough","for","func","go","goto",
        "if","import","interface","map","package","range","return","select","struct","switch","type","var",
        "true","false","nil"};
    static const std::set<std::string> sql = {
        "SELECT","FROM","WHERE","INSERT","INTO","VALUES","UPDATE","SET","DELETE","CREATE","TABLE","DROP","ALTER",
        "JOIN","LEFT","RIGHT","INNER","OUTER","ON","GROUP","BY","ORDER","HAVING","LIMIT","AS","AND","OR","NOT",
        "NULL","IS","IN","LIKE","DISTINCT","UNION","ALL","CASE","WHEN","THEN","ELSE","END","PRIMARY","KEY"};
    static const std::set<std::string> empty;
    if (lang == "cpp" || lang == "c++" || lang == "c" || lang == "cc" || lang == "cxx" || lang == "h" ||
        lang == "hpp" || lang == "java" || lang == "cs" || lang == "csharp" || lang == "kotlin" || lang == "kt" ||
        lang == "swift" || lang == "zig")
        return cpp;
    if (lang == "python" || lang == "py") return py;
    if (lang == "js" || lang == "javascript" || lang == "ts" || lang == "typescript" || lang == "jsx" ||
        lang == "tsx" || lang == "jsonc" || lang == "css" || lang == "scss")
        return js;
    if (lang == "sh" || lang == "bash" || lang == "shell" || lang == "zsh" || lang == "ocl" ||
        lang == "powershell" || lang == "ps1" || lang == "cmake" || lang == "makefile")
        return sh;
    if (lang == "rust" || lang == "rs") return rust;
    if (lang == "go" || lang == "golang") return go;
    if (lang == "sql") return sql;
    return empty;
}

bool isLangKnown(const std::string& lang) {
    static const std::set<std::string> known = {
        "cpp","c++","c","cc","cxx","h","hpp","java","cs","csharp","kotlin","kt","swift","zig","python","py",
        "js","javascript","ts","typescript","jsx","tsx","jsonc","css","scss","sh","bash","shell","zsh","ocl",
        "powershell","ps1","cmake","makefile","rust","rs","go","golang","sql","json","xml","html","yaml","yml"};
    return known.count(lang) != 0;
}

} // namespace

std::string highlightJsonLine(std::string_view code, const Theme& theme, bool color) {
    std::string out;
    size_t i = 0;
    while (i < code.size()) {
        char c = code[i];
        if (c == '"') {
            size_t end = i + 1;
            while (end < code.size()) {
                if (code[end] == '\\') { end += 2; continue; }
                if (code[end] == '"') { ++end; break; }
                ++end;
            }
            if (end > code.size()) end = code.size();
            size_t k = end;
            while (k < code.size() && (code[k] == ' ' || code[k] == '\t')) ++k;
            bool isKey = k < code.size() && code[k] == ':';
            Style s = fg(isKey ? theme.key : theme.stringLit, isKey);
            out += paint(code.substr(i, end - i), s, color);
            i = end;
            continue;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t end = i + 1;
            while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) || code[end] == '.' ||
                                         code[end] == '+' || code[end] == '-'))
                ++end;
            out += paint(code.substr(i, end - i), fg(theme.numberLit), color);
            i = end;
            continue;
        }
        if (std::isalpha(static_cast<unsigned char>(c))) {
            size_t end = i + 1;
            while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) || code[end] == '_')) ++end;
            std::string_view word = code.substr(i, end - i);
            if (word == "true" || word == "false" || word == "null")
                out += paint(word, fg(theme.keyword, true), color);
            else
                out += word;
            i = end;
            continue;
        }
        if (c == '{' || c == '}' || c == '[' || c == ']' || c == ':' || c == ',') {
            out += paint(std::string(1, c), fg(theme.muted), color);
            ++i;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

namespace {

std::string highlightCodeLine(std::string_view code, const std::string& lang, const Theme& theme, bool color) {
    if (lang == "json") return highlightJsonLine(code, theme, color);
    if (!isLangKnown(lang) || lang == "xml" || lang == "html" || lang == "yaml" || lang == "yml") {
        Style base;
        if (lang == "text" || lang == "txt" || lang.empty()) base = fg(theme.code);
        return paint(code, base, color);
    }
    const auto& kws = keywordsFor(lang);
    std::string comment = "//";
    bool hashComment = lang == "python" || lang == "py" || lang == "sh" || lang == "bash" || lang == "shell" ||
                       lang == "zsh" || lang == "ocl" || lang == "powershell" || lang == "ps1" || lang == "cmake" ||
                       lang == "makefile" || lang == "yaml" || lang == "yml";
    if (hashComment) comment = "#";
    if (lang == "sql") comment = "--";
    if (lang == "sql") {
        // SQL keywords are matched case-insensitively via a lookup set below.
    }
    std::string out;
    size_t i = 0;
    bool atLineStart = true;
    while (i < code.size()) {
        char c = code[i];
        if (c == ' ' || c == '\t') { out.push_back(c); ++i; continue; }
        if (startsWith(std::string_view(code).substr(i), comment)) {
            out += paint(code.substr(i), fg(theme.muted) | Style{false, {}, false, false, true, false, false}, color);
            break;
        }
        if (!hashComment && c == '/' && i + 1 < code.size() && code[i + 1] == '/') {
            out += paint(code.substr(i), fg(theme.muted), color);
            break;
        }
        if (c == '"' || c == '\'' || c == '`') {
            char q = c;
            size_t end = i + 1;
            while (end < code.size()) {
                if (code[end] == '\\') { end += 2; continue; }
                if (code[end] == q) { ++end; break; }
                ++end;
            }
            if (end > code.size()) end = code.size();
            out += paint(code.substr(i, end - i), fg(theme.stringLit), color);
            i = end;
            atLineStart = false;
            continue;
        }
        if ((c == '#' && (lang == "cpp" || lang == "c" || lang == "c++" || lang == "cc" || lang == "cxx" ||
                          lang == "h" || lang == "hpp" || lang == "cs" || lang == "csharp")) &&
            atLineStart)
        {
            out += paint(code.substr(i), fg(theme.keyword, true), color);
            break;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            size_t end = i + 1;
            while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) || code[end] == '.' ||
                                         code[end] == '_' || code[end] == '\''))
                ++end;
            out += paint(code.substr(i, end - i), fg(theme.numberLit), color);
            i = end;
            atLineStart = false;
            continue;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t end = i + 1;
            while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) || code[end] == '_')) ++end;
            std::string word(code.substr(i, end - i));
            bool kw = kws.count(word) != 0;
            if (lang == "sql") {
                std::string up = word;
                for (char& ch : up) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                kw = kws.count(up) != 0;
            }
            if (kw) out += paint(word, fg(theme.keyword, true), color);
            else if (!word.empty() && std::isupper(static_cast<unsigned char>(word[0])) && word.size() > 1 &&
                     (lang == "cpp" || lang == "c++" || lang == "java" || lang == "cs" || lang == "csharp" ||
                      lang == "rust" || lang == "go"))
                out += paint(word, fg(theme.warn), color);
            else out += word;
            i = end;
            atLineStart = false;
            continue;
        }
        out += paint(std::string(1, c), fg(theme.muted), color);
        ++i;
        atLineStart = false;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Block renderer
// ---------------------------------------------------------------------------

struct ListMarker {
    bool valid = false;
    bool ordered = false;
    int number = 0;
    int indent = 0;
    int contentStart = 0;
};

ListMarker parseListMarker(std::string_view line) {
    ListMarker m;
    int ind = leadingSpaces(line);
    if (ind >= static_cast<int>(line.size())) return m;
    size_t p = static_cast<size_t>(ind);
    if (line[p] == '-' || line[p] == '+' || line[p] == '*') {
        size_t after = p + 1;
        if (after >= line.size() || line[after] != ' ') return m;
        while (after < line.size() && line[after] == ' ') ++after;
        m.valid = true;
        m.indent = ind;
        m.contentStart = static_cast<int>(after);
        return m;
    }
    if (std::isdigit(static_cast<unsigned char>(line[p]))) {
        size_t q = p;
        int value = 0;
        int digits = 0;
        while (q < line.size() && std::isdigit(static_cast<unsigned char>(line[q])) && digits < 9) {
            value = value * 10 + (line[q] - '0');
            ++q;
            ++digits;
        }
        if (q < line.size() && (line[q] == '.' || line[q] == ')') && q + 1 < line.size() && line[q + 1] == ' ') {
            size_t after = q + 1;
            while (after < line.size() && line[after] == ' ') ++after;
            m.valid = true;
            m.ordered = true;
            m.number = value;
            m.indent = ind;
            m.contentStart = static_cast<int>(after);
        }
    }
    return m;
}

bool isHorizontalRule(std::string_view line) {
    std::string t;
    for (char c : line)
        if (c != ' ' && c != '\t') t.push_back(c);
    if (t.size() < 3) return false;
    char c = t[0];
    if (c != '-' && c != '*' && c != '_') return false;
    for (char x : t)
        if (x != c) return false;
    return true;
}

bool isFence(std::string_view line, char& fenceChar, int& fenceLen, std::string& info) {
    int ind = 0;
    while (ind < static_cast<int>(line.size()) && ind < 4 && line[static_cast<size_t>(ind)] == ' ') ++ind;
    if (ind > 3 || ind >= static_cast<int>(line.size())) return false;
    char c = line[static_cast<size_t>(ind)];
    if (c != '`' && c != '~') return false;
    int n = 0;
    while (ind + n < static_cast<int>(line.size()) && line[static_cast<size_t>(ind + n)] == c) ++n;
    if (n < 3) return false;
    fenceChar = c;
    fenceLen = n;
    info = trim(line.substr(static_cast<size_t>(ind + n)));
    return true;
}

bool isFenceClose(std::string_view line, char fenceChar, int fenceLen) {
    int ind = 0;
    while (ind < static_cast<int>(line.size()) && ind < 4 && line[static_cast<size_t>(ind)] == ' ') ++ind;
    if (ind > 3) return false;
    int n = 0;
    while (ind + n < static_cast<int>(line.size()) && line[static_cast<size_t>(ind + n)] == fenceChar) ++n;
    if (n < fenceLen) return false;
    for (size_t k = static_cast<size_t>(ind + n); k < line.size(); ++k)
        if (line[k] != ' ' && line[k] != '\t') return false;
    return true;
}

bool parseHeading(std::string_view line, int& level, std::string& text) {
    int ind = leadingSpaces(line);
    if (ind > 3) return false;
    size_t p = static_cast<size_t>(ind);
    int n = 0;
    while (p + static_cast<size_t>(n) < line.size() && line[p + static_cast<size_t>(n)] == '#') ++n;
    if (n < 1 || n > 6) return false;
    if (p + static_cast<size_t>(n) < line.size() && line[p + static_cast<size_t>(n)] != ' ') return false;
    size_t s = p + static_cast<size_t>(n);
    while (s < line.size() && line[s] == ' ') ++s;
    std::string t = trim(line.substr(s));
    while (!t.empty() && t.back() == '#') t.pop_back();
    t = trimRight(t);
    level = n;
    text = t;
    return true;
}

std::vector<std::string> splitTableRow(std::string_view line) {
    std::string t = trim(line);
    if (!t.empty() && t.front() == '|') t.erase(t.begin());
    if (!t.empty() && t.back() == '|') {
        bool escaped = t.size() >= 2 && t[t.size() - 2] == '\\';
        if (!escaped) t.pop_back();
    }
    std::vector<std::string> cells;
    std::string cur;
    bool inCode = false;
    for (size_t i = 0; i < t.size(); ++i) {
        char c = t[i];
        if (c == '\\' && i + 1 < t.size()) {
            cur.push_back(c);
            cur.push_back(t[++i]);
            continue;
        }
        if (c == '`') inCode = !inCode;
        if (c == '|' && !inCode) {
            cells.push_back(trim(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    cells.push_back(trim(cur));
    return cells;
}

bool parseDelimiterRow(std::string_view line, std::vector<int>& alignments) {
    if (line.find('|') == std::string_view::npos) return false;
    auto cells = splitTableRow(line);
    if (cells.empty()) return false;
    alignments.clear();
    for (auto& cell : cells) {
        std::string c = trim(cell);
        if (c.empty()) return false;
        int align = 0;
        if (c.front() == ':') { align |= 1; c.erase(c.begin()); }
        if (!c.empty() && c.back() == ':') { align |= 2; c.pop_back(); }
        if (c.empty()) return false;
        for (char ch : c)
            if (ch != '-') return false;
        int a = 0;
        if (align == 1) a = 0;
        else if (align == 2) a = 2;
        else if (align == 3) a = 1;
        alignments.push_back(a);
    }
    return true;
}

class Renderer {
public:
    Renderer(std::vector<std::string> lines, int width, bool color, const Theme& theme)
        : lines_(std::move(lines)), width_(std::max(20, width)), color_(color), theme_(theme),
          inline_(theme, color) {}

    std::string render(const std::string& separator = "\n\n") {
        renderBlocks();
        std::string out;
        for (size_t i = 0; i < blocks_.size(); ++i) {
            if (i) out += separator;
            out += blocks_[i];
        }
        return out;
    }

private:
    std::vector<std::string> lines_;
    int width_;
    bool color_;
    const Theme& theme_;
    InlineParser inline_;
    std::vector<std::string> blocks_;

    std::string paintChar(std::string_view s, const Style& st) const { return paint(s, st, color_); }

    bool startsBlock(size_t i) const {
        if (i >= lines_.size()) return false;
        const std::string& line = lines_[i];
        char fc; int fl; std::string info;
        int lv; std::string ht;
        if (isFence(line, fc, fl, info)) return true;
        if (parseHeading(line, lv, ht)) return true;
        if (isHorizontalRule(line)) return true;
        int ind = leadingSpaces(line);
        if (ind <= 3 && ind < static_cast<int>(line.size()) && line[static_cast<size_t>(ind)] == '>') return true;
        ListMarker m = parseListMarker(line);
        if (m.valid && m.indent <= 3) return true;
        if (i + 1 < lines_.size() && line.find('|') != std::string::npos) {
            std::vector<int> al;
            if (parseDelimiterRow(lines_[i + 1], al) && al.size() == splitTableRow(line).size()) return true;
        }
        return false;
    }

    void renderBlocks() {
        size_t i = 0;
        const size_t n = lines_.size();
        while (i < n) {
            if (isBlank(lines_[i])) { ++i; continue; }
            const std::string& line = lines_[i];

            char fc; int fl; std::string info;
            if (isFence(line, fc, fl, info)) {
                std::vector<std::string> code;
                ++i;
                while (i < n && !isFenceClose(lines_[i], fc, fl)) code.push_back(lines_[i++]);
                if (i < n) ++i;
                std::string lang = info;
                auto sp = lang.find_first_of(" \t{");
                if (sp != std::string::npos) lang = lang.substr(0, sp);
                lang = toLowerAscii(lang);
                blocks_.push_back(renderCode(code, lang));
                continue;
            }

            int level = 0; std::string htext;
            if (parseHeading(line, level, htext)) {
                blocks_.push_back(renderHeading(level, htext));
                ++i;
                continue;
            }

            // Setext headings.
            if (i + 1 < n) {
                std::string under = trim(lines_[i + 1]);
                bool allEq = under.size() >= 2 && under.find_first_not_of('=') == std::string::npos;
                bool allDash = under.size() >= 2 && under.find_first_not_of('-') == std::string::npos;
                if ((allEq || allDash) && !isHorizontalRule(line)) {
                    blocks_.push_back(renderHeading(allEq ? 1 : 2, trim(line)));
                    i += 2;
                    continue;
                }
            }

            if (isHorizontalRule(line)) {
                Style s = fg(theme_.muted);
                s.dim = true;
                blocks_.push_back(paintChar(repeat("─", std::max(3, width_)), s));
                ++i;
                continue;
            }

            int ind = leadingSpaces(line);
            if (ind <= 3 && static_cast<size_t>(ind) < line.size() && line[static_cast<size_t>(ind)] == '>') {
                std::vector<std::string> inner;
                size_t j = i;
                while (j < n) {
                    int qi = leadingSpaces(lines_[j]);
                    if (qi > 3 || static_cast<size_t>(qi) >= lines_[j].size() || lines_[j][static_cast<size_t>(qi)] != '>')
                        break;
                    std::string rest = lines_[j].substr(static_cast<size_t>(qi + 1));
                    if (!rest.empty() && rest[0] == ' ') rest.erase(rest.begin());
                    inner.push_back(rest);
                    ++j;
                }
                Renderer sub(inner, std::max(10, width_ - 2), color_, theme_);
                std::string body = sub.render("\n\n");
                Style bar = fg(theme_.accent2);
                std::string pre = paintChar("│ ", bar);
                std::string block;
                size_t start = 0;
                while (start <= body.size()) {
                    size_t nl = body.find('\n', start);
                    std::string part = nl == std::string::npos ? body.substr(start) : body.substr(start, nl - start);
                    if (!block.empty()) block += "\n";
                    block += pre + part;
                    if (nl == std::string::npos) break;
                    start = nl + 1;
                }
                blocks_.push_back(block);
                i = j;
                continue;
            }

            ListMarker first = parseListMarker(line);
            if (first.valid && first.indent <= 3) {
                size_t consumed = i;
                blocks_.push_back(renderList(i, consumed));
                i = consumed;
                continue;
            }

            // Table.
            if (i + 1 < n && line.find('|') != std::string::npos) {
                std::vector<int> align;
                if (parseDelimiterRow(lines_[i + 1], align) && splitTableRow(line).size() == align.size()) {
                    std::string tbl = renderTable(i, align);
                    blocks_.push_back(tbl);
                    continue;
                }
            }

            // Indented code block.
            if (ind >= 4) {
                std::vector<std::string> code;
                size_t j = i;
                while (j < n) {
                    if (isBlank(lines_[j])) { code.push_back(""); ++j; continue; }
                    if (leadingSpaces(lines_[j]) < 4) break;
                    code.push_back(lines_[j].substr(4));
                    ++j;
                }
                while (!code.empty() && code.back().empty()) code.pop_back();
                blocks_.push_back(renderCode(code, "text"));
                i = j;
                continue;
            }

            // Paragraph.
            std::string para;
            size_t j = i;
            while (j < n) {
                if (isBlank(lines_[j])) break;
                if (j > i && startsBlock(j)) break;
                std::string part = lines_[j];
                int lead = leadingSpaces(part);
                if (lead <= 3) part = part.substr(static_cast<size_t>(lead));
                std::string rt = trimRight(part);
                bool hard = rt.size() >= 2 && rt[rt.size() - 1] == ' ' && rt[rt.size() - 2] == ' ';
                if (!rt.empty() && rt.back() == '\\') {
                    rt.pop_back();
                    hard = true;
                }
                if (!para.empty()) para += ' ';
                para += trim(rt);
                if (hard) para += '\n';
                ++j;
            }
            auto spans = inline_.parse(para, Style{});
            auto wrapped = wrapSpans(spans, width_, width_);
            std::string block;
            for (size_t k = 0; k < wrapped.size(); ++k) {
                if (k) block += "\n";
                block += paintSpans(wrapped[k], color_);
            }
            blocks_.push_back(block);
            i = j;
        }
    }

    std::string renderHeading(int level, const std::string& text) {
        Color c = theme_.accent;
        std::string marker = "▌ ";
        if (level == 2) { c = theme_.accent2; marker = "▎ "; }
        else if (level == 3) { c = theme_.success; marker = "▸ "; }
        else if (level == 4) { c = theme_.warn; marker = "◆ "; }
        else if (level == 5) { c = theme_.info; marker = "◇ "; }
        else if (level == 6) { c = theme_.muted; marker = "· "; }
        Style prefix = fg(c, true);
        Style base = fg(c, level <= 4);
        auto spans = inline_.parse(text, base);
        auto wrapped = wrapSpans(spans, std::max(4, width_ - 2), std::max(4, width_ - 2));
        std::string out;
        for (size_t k = 0; k < wrapped.size(); ++k) {
            if (k) out += "\n";
            out += paintChar(marker, prefix) + paintSpans(wrapped[k], color_);
        }
        if (level == 1) {
            Style rs = fg(theme_.muted);
            rs.dim = true;
            out += "\n" + paintChar(repeat("─", std::max(3, width_)), rs);
        }
        return out;
    }

    std::string renderCode(const std::vector<std::string>& code, const std::string& lang) {
        Style frame = fg(theme_.muted);
        Style label = fg(theme_.accent2, true);
        std::string name = lang.empty() ? "code" : lang;
        int used = 5 + displayWidth(name) + 1;
        int dashes = std::max(2, width_ - used);
        std::string out = paint("  ╭─ ", frame, color_) + paint(name, label, color_) + " " +
                          paint(repeat("─", dashes), frame, color_);
        int avail = std::max(4, width_ - 4);
        for (const auto& raw : code) {
            std::string hl = highlightCodeLine(raw, lang, theme_, color_);
            if (displayWidth(hl) > avail) hl = truncateAnsi(hl, avail);
            out += "\n" + paint("  │ ", frame, color_) + hl;
        }
        out += "\n" + paint("  ╰─" + repeat("─", std::max(3, width_ - 4)), frame, color_);
        return out;
    }

    std::string renderList(size_t start, size_t& consumed) {
        size_t j = start;
        const ListMarker first = parseListMarker(lines_[j]);
        const int baseIndent = first.indent;
        const bool ordered = first.ordered;
        int number = first.number;
        std::vector<std::string> items;
        while (j < lines_.size()) {
            ListMarker m = parseListMarker(lines_[j]);
            if (!m.valid || m.indent != baseIndent || m.ordered != ordered) break;
            std::vector<std::string> content;
            content.push_back(lines_[j].substr(static_cast<size_t>(m.contentStart)));
            ++j;
            size_t blankRun = 0;
            bool endList = false;
            size_t endPos = j;
            while (j < lines_.size()) {
                if (isBlank(lines_[j])) { ++blankRun; ++j; continue; }
                int ind = leadingSpaces(lines_[j]);
                ListMarker nm = parseListMarker(lines_[j]);
                if (nm.valid && nm.indent == baseIndent) {
                    if (nm.ordered != ordered) { endList = true; endPos = j; }
                    break;
                }
                if (ind > baseIndent) {
                    for (; blankRun > 0; --blankRun) content.push_back("");
                    int strip = std::min(ind, m.contentStart);
                    content.push_back(lines_[j].substr(static_cast<size_t>(strip)));
                    ++j;
                    continue;
                }
                endList = true;
                endPos = j;
                break;
            }
            bool loose = false;
            for (const auto& c : content)
                if (isBlank(c)) loose = true;

            std::string markerText;
            Style markerStyle = fg(theme_.accent2, true);
            bool task = false, checked = false;
            if (!content.empty()) {
                const std::string& c0 = content[0];
                if (c0.size() >= 3 && c0[0] == '[' && c0[2] == ']' && (c0[1] == ' ' || c0[1] == 'x' || c0[1] == 'X') &&
                    (c0.size() == 3 || c0[3] == ' '))
                {
                    task = true;
                    checked = c0[1] == 'x' || c0[1] == 'X';
                    content[0] = c0.size() > 4 ? c0.substr(4) : std::string();
                }
            }
            if (task) {
                markerText = checked ? "☑" : "☐";
                markerStyle = checked ? fg(theme_.success, true) : fg(theme_.accent2, true);
            } else if (ordered) {
                markerText = std::to_string(number++);
                markerStyle = fg(theme_.accent2, true);
            } else {
                markerText = "•";
                markerStyle = fg(theme_.accent, true);
            }
            std::string prefix = markerText + " ";
            int prefixW = displayWidth(prefix);
            int contentWidth = std::max(8, width_ - prefixW);
            Renderer sub(content, contentWidth, color_, theme_);
            std::string body = sub.render(loose ? "\n\n" : "\n");
            std::vector<std::string> bodyLines = splitLines(body);
            if (bodyLines.empty()) bodyLines.push_back("");
            std::string itemOut;
            for (size_t k = 0; k < bodyLines.size(); ++k) {
                if (k) itemOut += "\n";
                if (k == 0) itemOut += paint(prefix, markerStyle, color_);
                else itemOut += spaces(prefixW);
                itemOut += bodyLines[k];
            }
            items.push_back(itemOut);
            if (endList) { j = endPos; break; }
        }
        consumed = std::max(j, start + 1);
        std::string out;
        for (size_t k = 0; k < items.size(); ++k) {
            if (k) out += "\n";
            out += items[k];
        }
        return out;
    }

    std::string renderTable(size_t& i, std::vector<int>& align) {
        const size_t n = lines_.size();
        size_t ncols = align.size();
        auto header = splitTableRow(lines_[i]);
        std::vector<std::vector<std::string>> rows;
        size_t j = i + 2;
        while (j < n && !isBlank(lines_[j]) && lines_[j].find('|') != std::string::npos) {
            rows.push_back(splitTableRow(lines_[j]));
            ++j;
        }
        std::vector<Spans> headerSpans(ncols);
        std::vector<std::vector<Spans>> bodySpans;
        std::vector<int> widths(ncols, 3);
        for (size_t c = 0; c < ncols; ++c) {
            std::string cell = c < header.size() ? header[c] : "";
            headerSpans[c] = inline_.parse(cell, fg(theme_.accent, true));
            widths[c] = std::max(widths[c], displayWidth(paintSpans(headerSpans[c], false)));
            widths[c] = std::max(widths[c], displayWidth(stripAnsi(paintSpans(headerSpans[c], color_))));
        }
        for (const auto& r : rows) {
            std::vector<Spans> row(ncols);
            for (size_t c = 0; c < ncols; ++c) {
                std::string cell = c < r.size() ? r[c] : "";
                row[c] = inline_.parse(cell, Style{});
                int w = displayWidth(paintSpans(row[c], false));
                widths[c] = std::max(widths[c], w);
            }
            bodySpans.push_back(std::move(row));
        }
        // Shrink wide columns until the table fits.
        auto totalWidth = [&]() {
            int tw = 1;
            for (int w : widths) tw += w + 3;
            return tw;
        };
        while (totalWidth() > width_) {
            int widest = -1;
            for (size_t c = 0; c < ncols; ++c)
                if (widths[c] > 3 && (widest < 0 || widths[c] > widths[static_cast<size_t>(widest)]))
                    widest = static_cast<int>(c);
            if (widest < 0) break;
            --widths[static_cast<size_t>(widest)];
        }

        Style border = fg(theme_.muted);
        Style corner = fg(theme_.accent2);
        auto line = [&](std::string_view l, std::string_view mid, std::string_view r, const Style& st) {
            std::string s = paintChar(l, st);
            for (size_t c = 0; c < ncols; ++c) {
                if (c) s += paintChar(mid, st);
                s += paintChar(repeat("─", widths[c] + 2), st);
            }
            s += paintChar(r, st);
            return s;
        };

        std::vector<std::string> out;
        out.push_back(line("┌", "┬", "┐", corner));
        auto emitRow = [&](const std::vector<Spans>& cells, bool isHeader) {
            std::vector<std::vector<Spans>> wrapped(ncols);
            int height = 1;
            for (size_t c = 0; c < ncols; ++c) {
                wrapped[c] = wrapSpans(cells[c], widths[c], widths[c]);
                height = std::max(height, static_cast<int>(wrapped[c].size()));
            }
            for (int k = 0; k < height; ++k) {
                std::string rowStr = paintChar("│", border);
                for (size_t c = 0; c < ncols; ++c) {
                    Spans sp;
                    if (k < static_cast<int>(wrapped[c].size())) sp = wrapped[c][static_cast<size_t>(k)];
                    std::string content = paintSpans(sp, color_);
                    int al = align[c];
                    if (isHeader) al = 0;
                    rowStr += " " + padAnsi(content, widths[c], al) + " " + paintChar("│", border);
                }
                out.push_back(rowStr);
            }
        };
        emitRow(headerSpans, true);
        out.push_back(line("├", "┼", "┤", border));
        for (const auto& row : bodySpans) emitRow(row, false);
        out.push_back(line("└", "┴", "┘", corner));
        i = j;
        std::string result;
        for (size_t k = 0; k < out.size(); ++k) {
            if (k) result += "\n";
            result += out[k];
        }
        return result;
    }
};

} // namespace

std::string renderMarkdown(std::string_view source, const MarkdownOptions& options) {
    const Theme& theme = options.theme ? *options.theme : themeByName("aurora");
    int width = clampInt(options.width, 20, 500);
    // Strip BOM and normalise line endings / tabs.
    if (startsWith(source, "\xEF\xBB\xBF")) source.remove_prefix(3);
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos <= source.size()) {
        size_t nl = source.find('\n', pos);
        std::string_view ln = nl == std::string_view::npos ? source.substr(pos) : source.substr(pos, nl - pos);
        if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
        std::string expanded;
        expanded.reserve(ln.size());
        for (char c : ln) {
            if (c == '\t') expanded += "    ";
            else expanded.push_back(c);
        }
        lines.push_back(std::move(expanded));
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    if (lines.empty() || (lines.size() == 1 && lines[0].empty())) return "";
    Renderer r(std::move(lines), width, options.color, theme);
    return r.render() + "\n";
}

} // namespace ocl
