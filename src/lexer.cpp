#include "lexer.hpp"

#include "utf8.hpp"

#include <cctype>

namespace ocl {

namespace {

bool isWordBreak(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '|' || c == '&' || c == ';' ||
           c == '<' || c == '>' || c == '{' || c == '}';
}

// s[i] == '$' && s[i+1] == '(' ; returns index just past the matching ')'.
size_t skipDollarParen(std::string_view s, size_t i) {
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
                if (s[i] == '$' && i + 1 < s.size() && s[i + 1] == '(') { i = skipDollarParen(s, i); continue; }
                ++i;
            }
            if (i < s.size()) ++i;
            continue;
        }
        if (c == '$' && i + 1 < s.size() && s[i + 1] == '(') { i = skipDollarParen(s, i); continue; }
        if (c == '(') ++depth;
        else if (c == ')') --depth;
        ++i;
    }
    return i;
}

std::string stripComment(std::string_view line) {
    bool single = false, dbl = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (single) {
            if (c == '\'') single = false;
            continue;
        }
        if (c == '\\' && !single && i + 1 < line.size()) { ++i; continue; }
        if (dbl) {
            if (c == '"') dbl = false;
            else if (c == '$' && i + 1 < line.size() && line[i + 1] == '(') { i = skipDollarParen(line, i) - 1; }
            continue;
        }
        if (c == '\'') { single = true; continue; }
        if (c == '"') { dbl = true; continue; }
        if (c == '$' && i + 1 < line.size() && line[i + 1] == '(') { i = skipDollarParen(line, i) - 1; continue; }
        if (c == '#') {
            // "${#name}" is a length expansion, not a comment.
            bool inBracedVar = i >= 2 && line[i - 1] == '{' && line[i - 2] == '$';
            bool wordStart = (i == 0) || line[i - 1] == ' ' || line[i - 1] == '\t' || line[i - 1] == ';' ||
                             line[i - 1] == '|' || line[i - 1] == '&' || line[i - 1] == '(' || line[i - 1] == '{';
            if (wordStart && !inBracedVar) return std::string(line.substr(0, i));
        }
    }
    return std::string(line);
}

bool endsWithContinuation(const std::string& s) {
    static const char* suffixes[] = {"|>", "&&", "||", "=>", "|", "{", "[", ";", "="};
    for (const char* suf : suffixes) {
        if (endsWith(trimRight(s), suf)) return true;
    }
    return false;
}

bool startsWithContinuation(const std::string& s) {
    if (startsWith(s, "|") || startsWith(s, "&&") || startsWith(s, "||")) return true;
    if (startsWith(s, "}") || startsWith(s, "]")) return true;
    if (s == "else" || startsWith(s, "else ") || startsWith(s, "else{")) return true;
    return false;
}

} // namespace

std::string prepareSource(std::string_view source) {
    if (startsWith(source, "\xEF\xBB\xBF")) source.remove_prefix(3);
    std::vector<std::string> logical;
    size_t pos = 0;
    while (pos <= source.size()) {
        size_t nl = source.find('\n', pos);
        std::string_view raw = nl == std::string_view::npos ? source.substr(pos) : source.substr(pos, nl - pos);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        std::string line = stripComment(raw);
        line = trim(line);
        if (!line.empty()) {
            bool splice = false;
            if (line.back() == '\\') {
                size_t bs = 0;
                for (size_t k = line.size(); k > 0 && line[k - 1] == '\\'; --k) ++bs;
                if (bs % 2 == 1) {
                    line.pop_back();
                    line = trimRight(line);
                    splice = true;
                }
            }
            if (!line.empty()) logical.push_back(line);
            if (splice && !logical.empty()) logical.back() += "\x01"; // splice marker, resolved below
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    std::string out;
    for (size_t i = 0; i < logical.size(); ++i) {
        std::string line = logical[i];
        bool spliceNext = false;
        if (!line.empty() && line.back() == '\x01') { line.pop_back(); spliceNext = true; }
        bool splicePrev = i > 0 && !logical[i - 1].empty() && logical[i - 1].back() == '\x01';
        if (i > 0) {
            if (splicePrev) {
                out += " ";
            } else {
                const std::string& prev = logical[i - 1];
                std::string prevTrim = prev;
                if (!prevTrim.empty() && prevTrim.back() == '\x01') prevTrim.pop_back();
                bool noSep = endsWithContinuation(prevTrim) || startsWithContinuation(line);
                out += noSep ? " " : " ; ";
            }
        }
        out += line;
        (void)spliceNext;
    }
    return out;
}

LexResult lexSource(std::string_view source) {
    LexResult res;
    size_t i = 0;
    int line = 1;
    const size_t n = source.size();
    auto push = [&](TokKind k, std::string text) { res.tokens.push_back({k, std::move(text), line}); };

    while (i < n) {
        char c = source[i];
        if (c == '\n') { ++line; ++i; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
        if (c == '#') {
            while (i < n && source[i] != '\n') ++i;
            continue;
        }
        // Multi-character operators.
        auto at = [&](std::string_view op) { return source.substr(i, op.size()) == op; };
        if (at("2>&1")) { push(TokKind::MergeErr, "2>&1"); i += 4; continue; }
        if (at("2>>")) { push(TokKind::ErrAppend, "2>>"); i += 3; continue; }
        if (at("2>")) { push(TokKind::ErrOut, "2>"); i += 2; continue; }
        if (at("&>>")) { push(TokKind::BothAppend, "&>>"); i += 3; continue; }
        if (at("&>")) { push(TokKind::BothOut, "&>"); i += 2; continue; }
        if (at("=>")) { push(TokKind::Arrow, "=>"); i += 2; continue; }
        if (at("|>")) { push(TokKind::Flow, "|>"); i += 2; continue; }
        if (at("&&")) { push(TokKind::And, "&&"); i += 2; continue; }
        if (at("||")) { push(TokKind::Or, "||"); i += 2; continue; }
        if (at(">>")) { push(TokKind::Append, ">>"); i += 2; continue; }
        if (c == '|') { push(TokKind::Pipe, "|"); ++i; continue; }
        if (c == '>') { push(TokKind::Out, ">"); ++i; continue; }
        if (c == '<') { push(TokKind::In, "<"); ++i; continue; }
        if (c == ';') { push(TokKind::Semi, ";"); ++i; continue; }
        if (c == '{') { push(TokKind::LBrace, "{"); ++i; continue; }
        if (c == '}') { push(TokKind::RBrace, "}"); ++i; continue; }
        if (c == '&') {
            res.error = "syntax error at line " + std::to_string(line) +
                        ": unexpected '&' (background jobs are not supported; use && or &>file)";
            return res;
        }
        if (c == '\'') {
            ++i;
            std::string raw = "'";
            bool closed = false;
            while (i < n) {
                if (source[i] == '\'') { raw += "'"; ++i; closed = true; break; }
                if (source[i] == '\n') ++line;
                raw += source[i++];
            }
            if (!closed) {
                res.error = "syntax error at line " + std::to_string(line) + ": unterminated single quote";
                return res;
            }
            res.tokens.push_back({TokKind::Word, std::move(raw), line});
            continue;
        }
        if (c == '"') {
            ++i;
            std::string raw = "\"";
            bool closed = false;
            while (i < n) {
                char d = source[i];
                if (d == '\\' && i + 1 < n) {
                    raw += d;
                    raw += source[i + 1];
                    if (source[i + 1] == '\n') ++line;
                    i += 2;
                    continue;
                }
                if (d == '$' && i + 1 < n && source[i + 1] == '(') {
                    size_t end = skipDollarParen(source, i);
                    raw.append(source.substr(i, end - i));
                    i = end;
                    continue;
                }
                if (d == '"') { raw += '"'; ++i; closed = true; break; }
                if (d == '\n') ++line;
                raw += d;
                ++i;
            }
            if (!closed) {
                res.error = "syntax error at line " + std::to_string(line) + ": unterminated double quote";
                return res;
            }
            res.tokens.push_back({TokKind::Word, std::move(raw), line});
            continue;
        }
        // Plain word (possibly with embedded quotes, escapes, expansions).
        std::string raw;
        while (i < n) {
            char d = source[i];
            if (isWordBreak(d)) break;
            if (d == '\'') {
                raw += d;
                ++i;
                bool closed = false;
                while (i < n) {
                    if (source[i] == '\'') { raw += '\''; ++i; closed = true; break; }
                    if (source[i] == '\n') ++line;
                    raw += source[i++];
                }
                if (!closed) {
                    res.error = "syntax error at line " + std::to_string(line) + ": unterminated single quote";
                    return res;
                }
                continue;
            }
            if (d == '"') {
                raw += d;
                ++i;
                bool closed = false;
                while (i < n) {
                    char e = source[i];
                    if (e == '\\' && i + 1 < n) { raw += e; raw += source[i + 1]; i += 2; continue; }
                    if (e == '$' && i + 1 < n && source[i + 1] == '(') {
                        size_t end = skipDollarParen(source, i);
                        raw.append(source.substr(i, end - i));
                        i = end;
                        continue;
                    }
                    if (e == '"') { raw += '"'; ++i; closed = true; break; }
                    if (e == '\n') ++line;
                    raw += e;
                    ++i;
                }
                if (!closed) {
                    res.error = "syntax error at line " + std::to_string(line) + ": unterminated double quote";
                    return res;
                }
                continue;
            }
            if (d == '\\') {
                raw += d;
                ++i;
                if (i < n) { if (source[i] == '\n') ++line; raw += source[i++]; }
                continue;
            }
            if (d == '$' && i + 1 < n && source[i + 1] == '(') {
                size_t end = skipDollarParen(source, i);
                raw.append(source.substr(i, end - i));
                i = end;
                continue;
            }
            if (d == '$' && i + 1 < n && source[i + 1] == '{') {
                size_t end = i + 2;
                while (end < n && source[end] != '}') ++end;
                if (end < n) {
                    raw.append(source.substr(i, end - i + 1));
                    i = end + 1;
                    continue;
                }
            }
            raw += d;
            ++i;
        }
        if (raw.empty()) {
            res.error = "syntax error at line " + std::to_string(line) + ": unexpected character";
            return res;
        }
        res.tokens.push_back({TokKind::Word, std::move(raw), line});
    }
    res.ok = true;
    return res;
}

} // namespace ocl
