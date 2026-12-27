#pragma once

#include "lexer.hpp"

#include <map>
#include <string>
#include <vector>

namespace ocl {

struct Stage {
    std::vector<std::string> words;
    std::string inFile, outFile, errFile;
    bool outAppend = false;
    bool errAppend = false;
    bool mergeErr = false; // 2>&1
};

struct Pipeline {
    std::vector<Stage> stages;
};

enum class ChainOp { Seq, And, Or };

struct ChainItem {
    Pipeline pipeline;
    ChainOp opAfter = ChainOp::Seq;
};

struct Statement;

struct Block {
    std::vector<Statement> statements;
};

struct Statement {
    enum class Kind { Command, Capture, When, For } kind = Kind::Command;
    std::vector<ChainItem> chain; // Command, Capture, When condition, or bracketed For source
    std::string name;             // capture target or loop variable (bare name)
    std::vector<std::string> words; // For: word-list source
    bool bracketSource = false;
    Block body;
    Block elseBody;
};

struct ParseResult {
    bool ok = false;
    Block program;
    std::string error;
};

/* Parse token stream; first expands aliases at command positions. */
ParseResult parseTokens(std::vector<Token> tokens, const std::map<std::string, std::string>& aliases);

} // namespace ocl
