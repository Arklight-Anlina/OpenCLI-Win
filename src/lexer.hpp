#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ocl {

enum class TokKind {
    Word,
    Pipe, Flow, And, Or, Semi, Arrow,
    Out, Append, In, ErrOut, ErrAppend, BothOut, BothAppend, MergeErr,
    LBrace, RBrace
};

struct Token {
    TokKind kind = TokKind::Word;
    std::string text;
    int line = 1;
};

struct LexResult {
    bool ok = false;
    std::vector<Token> tokens;
    std::string error;
};

/*
 * Turn free-form script text into a single-line statement stream:
 * physical newlines become ';' between statements while Flow blocks and
 * trailing operators keep their natural continuation.
 */
std::string prepareSource(std::string_view source);

/* Tokenize prepared source. Quotes stay in Word tokens for later expansion. */
LexResult lexSource(std::string_view source);

} // namespace ocl
