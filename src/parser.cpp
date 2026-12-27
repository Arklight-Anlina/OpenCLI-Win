#include "parser.hpp"

#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <set>

namespace ocl {

namespace {

bool isRedirect(TokKind k) {
    switch (k) {
    case TokKind::Out: case TokKind::Append: case TokKind::In:
    case TokKind::ErrOut: case TokKind::ErrAppend:
    case TokKind::BothOut: case TokKind::BothAppend:
        return true;
    default:
        return false;
    }
}

bool isSeparatorOp(TokKind k) {
    return k == TokKind::Pipe || k == TokKind::Flow || k == TokKind::And || k == TokKind::Or ||
           k == TokKind::Semi || k == TokKind::LBrace;
}

bool validIdentifier(std::string_view s) {
    if (s.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

std::string stripDollar(std::string_view raw) {
    if (!raw.empty() && raw[0] == '$') raw.remove_prefix(1);
    return std::string(raw);
}

bool expandAliases(std::vector<Token>& work, const std::map<std::string, std::string>& aliases, std::string& error) {
    std::vector<Token> out;
    out.reserve(work.size());
    std::set<std::string> active;
    bool expectingCommand = true;
    bool expectingOperand = false;
    bool first = true;
    int guard = 0;
    size_t i = 0;
    while (i < work.size()) {
        Token t = work[i];
        if (isRedirect(t.kind)) {
            out.push_back(t);
            expectingOperand = true;
            ++i;
            continue;
        }
        if (expectingOperand) {
            out.push_back(t);
            expectingOperand = false;
            ++i;
            continue;
        }
        if (isSeparatorOp(t.kind)) {
            out.push_back(t);
            expectingCommand = true;
            active.clear();
            ++i;
            continue;
        }
        if (t.kind != TokKind::Word) {
            out.push_back(t);
            expectingCommand = false;
            active.clear();
            ++i;
            continue;
        }
        (void)first;
        first = false;
        if (expectingCommand) {
            const std::string& name = t.text;
            bool reserved = name == "let" || name == "when" || name == "for" || name == "in" || name == "else";
            if (!reserved) {
                auto it = aliases.find(name);
                if (it != aliases.end() && active.find(name) == active.end()) {
                    if (++guard > 256) {
                        error = "alias expansion is too deep";
                        return false;
                    }
                    LexResult lr = lexSource(it->second);
                    if (!lr.ok) {
                        error = "alias '" + name + "': " + lr.error;
                        return false;
                    }
                    work.erase(work.begin() + static_cast<std::ptrdiff_t>(i));
                    work.insert(work.begin() + static_cast<std::ptrdiff_t>(i), lr.tokens.begin(), lr.tokens.end());
                    active.insert(name);
                    // The replacement is rescanned in command position.
                    expectingCommand = true;
                    continue;
                }
            }
            out.push_back(t);
            expectingCommand = false;
            active.clear();
            ++i;
            continue;
        }
        out.push_back(t);
        ++i;
    }
    work.swap(out);
    return true;
}

class Parser {
public:
    explicit Parser(const std::vector<Token>& tokens) : toks_(tokens) {}

    ParseResult parseProgram() {
        ParseResult res;
        if (!parseStatements(res.program, false)) {
            res.ok = false;
            res.error = error_;
            return res;
        }
        if (pos_ < toks_.size()) {
            fail("unexpected '" + toks_[pos_].text + "'");
            res.ok = false;
            res.error = error_;
            return res;
        }
        res.ok = true;
        return res;
    }

private:
    const std::vector<Token>& toks_;
    size_t pos_ = 0;
    std::string error_;

    bool atEnd() const { return pos_ >= toks_.size(); }
    const Token& peek(size_t off = 0) const {
        static const Token eof{TokKind::Word, "", 0};
        return pos_ + off < toks_.size() ? toks_[pos_ + off] : eof;
    }
    const Token& take() { return toks_[pos_++]; }
    bool isWord(const Token& t, std::string_view w) const { return t.kind == TokKind::Word && t.text == w; }

    bool fail(const std::string& msg) {
        if (error_.empty()) {
            int line = atEnd() ? (toks_.empty() ? 1 : toks_.back().line) : peek().line;
            error_ = "syntax error at line " + std::to_string(line) + ": " + msg;
        }
        return false;
    }

    bool expectWord(std::string_view w, const char* what) {
        if (!isWord(peek(), w)) return fail(std::string("expected ") + what + " before '" + (atEnd() ? "end of input" : peek().text) + "'");
        ++pos_;
        return true;
    }

    bool expectBraceBlock(Block& out) {
        if (atEnd() || peek().kind != TokKind::LBrace) {
            return fail("expected '{' to open a block");
        }
        ++pos_;
        if (!parseStatements(out, true)) return false;
        if (atEnd() || peek().kind != TokKind::RBrace) return fail("expected '}' to close a block");
        ++pos_;
        return true;
    }

    bool parseStatements(Block& out, bool insideBlock) {
        while (!atEnd()) {
            if (peek().kind == TokKind::RBrace) {
                if (!insideBlock) return fail("unexpected '}'");
                break;
            }
            if (peek().kind == TokKind::Semi) { ++pos_; continue; }
            Statement st;
            if (!parseStatement(st)) return false;
            out.statements.push_back(std::move(st));
            if (atEnd()) break;
            if (peek().kind == TokKind::Semi) { ++pos_; continue; }
            if (peek().kind == TokKind::RBrace) {
                if (!insideBlock) return fail("unexpected '}'");
                break;
            }
            return fail("unexpected '" + peek().text + "' (missing ';' or newline?)");
        }
        if (insideBlock && atEnd()) return fail("missing '}' before end of input");
        return true;
    }

    bool parseVarName(std::string& bare) {
        if (atEnd() || peek().kind != TokKind::Word) return fail("expected a variable name");
        std::string raw = take().text;
        bare = stripDollar(raw);
        if (!validIdentifier(bare)) return fail("invalid variable name '" + raw + "'");
        return true;
    }

    bool parseStatement(Statement& st) {
        if (atEnd() || peek().kind != TokKind::Word) {
            return fail("expected a command before '" + (atEnd() ? std::string("end of input") : peek().text) + "'");
        }
        std::string head = peek().text;
        if (head == "let") {
            ++pos_;
            st.kind = Statement::Kind::Capture;
            if (atEnd() || peek().kind != TokKind::Word) return fail("expected $name after 'let'");
            std::string raw = take().text;
            st.name = stripDollar(raw);
            if (!validIdentifier(st.name)) return fail("invalid variable name '" + raw + "'");
            if (!expectWord("=", "'=' after variable name")) return false;
            if (!parseChain(st.chain, false)) return false;
            if (st.chain.empty()) return fail("expected a pipeline after '='");
            return true;
        }
        if (head == "when") {
            ++pos_;
            st.kind = Statement::Kind::When;
            if (!parseChain(st.chain, false)) return false;
            if (st.chain.empty()) return fail("expected a condition after 'when'");
            if (!expectBraceBlock(st.body)) return false;
            if (isWord(peek(), "else")) {
                ++pos_;
                if (isWord(peek(), "when")) {
                    Statement nested;
                    if (!parseStatement(nested)) return false;
                    if (nested.kind != Statement::Kind::When) return fail("expected 'when' after 'else'");
                    st.elseBody.statements.push_back(std::move(nested));
                } else {
                    if (!expectBraceBlock(st.elseBody)) return false;
                }
            }
            return true;
        }
        if (head == "for") {
            ++pos_;
            st.kind = Statement::Kind::For;
            if (!parseVarName(st.name)) return false;
            if (!expectWord("in", "'in' after loop variable")) return false;
            if (isWord(peek(), "[")) {
                ++pos_;
                st.bracketSource = true;
                if (!parseChain(st.chain, true)) return false;
                if (st.chain.empty()) return fail("expected a pipeline between '[' and ']'");
                if (!isWord(peek(), "]")) return fail("expected ']' after loop source pipeline");
                ++pos_;
            } else {
                while (!atEnd() && peek().kind == TokKind::Word) {
                    st.words.push_back(peek().text);
                    ++pos_;
                }
                if (st.words.empty()) return fail("expected words or '[' after 'in'");
            }
            if (!expectBraceBlock(st.body)) return false;
            return true;
        }
        if (head == "else" || head == "in") {
            return fail("unexpected '" + head + "' outside its matching construct");
        }
        if (!parseChain(st.chain, false)) return false;
        if (st.chain.empty()) return fail("expected a command");
        if (!atEnd() && peek().kind == TokKind::Arrow) {
            ++pos_;
            if (atEnd() || peek().kind != TokKind::Word) return fail("expected $name after '=>'");
            std::string raw = take().text;
            st.kind = Statement::Kind::Capture;
            st.name = stripDollar(raw);
            if (!validIdentifier(st.name)) return fail("invalid capture variable '" + raw + "'");
        } else {
            st.kind = Statement::Kind::Command;
        }
        return true;
    }

    bool parseChain(std::vector<ChainItem>& chain, bool stopAtBracket) {
        while (true) {
            ChainItem item;
            if (!parsePipeline(item.pipeline, stopAtBracket)) return false;
            if (!atEnd() && (peek().kind == TokKind::And || peek().kind == TokKind::Or)) {
                item.opAfter = peek().kind == TokKind::And ? ChainOp::And : ChainOp::Or;
                ++pos_;
                chain.push_back(std::move(item));
                continue;
            }
            item.opAfter = ChainOp::Seq;
            chain.push_back(std::move(item));
            // Inside [ ... ] several pipelines may be sequenced with ';'.
            if (stopAtBracket && !atEnd() && peek().kind == TokKind::Semi) {
                ++pos_;
                if (!atEnd() && peek().kind == TokKind::Word && peek().text == "]") break;
                continue;
            }
            break;
        }
        return true;
    }

    bool parsePipeline(Pipeline& pipe, bool stopAtBracket) {
        if (!parseStage(pipe, stopAtBracket)) return false;
        while (!atEnd() && (peek().kind == TokKind::Pipe || peek().kind == TokKind::Flow)) {
            ++pos_;
            if (!parseStage(pipe, stopAtBracket)) return false;
        }
        return true;
    }

    bool parseStage(Pipeline& pipe, bool stopAtBracket) {
        Stage st;
        while (!atEnd()) {
            const Token& t = peek();
            if (isRedirect(t.kind)) {
                TokKind k = take().kind;
                if (atEnd() || peek().kind != TokKind::Word) return fail("expected a file name after redirection");
                std::string target = take().text;
                switch (k) {
                case TokKind::Out: st.outFile = target; st.outAppend = false; break;
                case TokKind::Append: st.outFile = target; st.outAppend = true; break;
                case TokKind::In: st.inFile = target; break;
                case TokKind::ErrOut: st.errFile = target; st.errAppend = false; break;
                case TokKind::ErrAppend: st.errFile = target; st.errAppend = true; break;
                case TokKind::BothOut: st.outFile = target; st.errFile = target; st.outAppend = false; st.errAppend = false; break;
                case TokKind::BothAppend: st.outFile = target; st.errFile = target; st.outAppend = true; st.errAppend = true; break;
                default: break;
                }
                continue;
            }
            if (t.kind == TokKind::MergeErr) { ++pos_; st.mergeErr = true; continue; }
            if (t.kind == TokKind::Word) {
                if (stopAtBracket && t.text == "]") break;
                st.words.push_back(t.text);
                ++pos_;
                continue;
            }
            break;
        }
        if (st.words.empty()) return fail("missing command (a redirection needs a command)");
        pipe.stages.push_back(std::move(st));
        return true;
    }
};

/* Allow "for $x in [pipeline]" without requiring spaces next to [ and ]. */
std::vector<Token> normalizeBracketSources(std::vector<Token> in) {
    for (size_t i = 0; i + 3 < in.size(); ++i) {
        if (in[i].kind != TokKind::Word || in[i].text != "for") continue;
        if (in[i + 1].kind != TokKind::Word || in[i + 2].kind != TokKind::Word || in[i + 2].text != "in") continue;
        size_t j = i + 3;
        if (j >= in.size() || in[j].kind != TokKind::Word || in[j].text.empty() || in[j].text[0] != '[') continue;
        if (in[j].text.size() > 1) {
            std::string rest = in[j].text.substr(1);
            in[j].text = "[";
            Token t;
            t.kind = TokKind::Word;
            t.text = rest;
            t.line = in[j].line;
            in.insert(in.begin() + static_cast<std::ptrdiff_t>(j) + 1, t);
        }
        size_t end = in.size();
        for (size_t k = j + 1; k < in.size(); ++k) {
            if (in[k].kind != TokKind::Word) continue;
            if (in[k].text == "]") { end = k; break; }
            if (!in[k].text.empty() && in[k].text.back() == ']' && in[k].text.front() != '\'' && in[k].text.front() != '"') {
                std::string base = in[k].text.substr(0, in[k].text.size() - 1);
                in[k].text = base;
                Token t;
                t.kind = TokKind::Word;
                t.text = "]";
                t.line = in[k].line;
                in.insert(in.begin() + static_cast<std::ptrdiff_t>(k) + 1, t);
                end = k + 1;
                break;
            }
        }
        if (end < in.size()) i = end;
    }
    return in;
}

} // namespace

ParseResult parseTokens(std::vector<Token> tokens, const std::map<std::string, std::string>& aliases) {
    ParseResult res;
    std::string aerr;
    if (!expandAliases(tokens, aliases, aerr)) {
        res.error = aerr;
        return res;
    }
    tokens = normalizeBracketSources(std::move(tokens));
    Parser parser(tokens);
    return parser.parseProgram();
}

} // namespace ocl
