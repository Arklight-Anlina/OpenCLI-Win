#pragma once

#include "parser.hpp"
#include "theme.hpp"

#include <opencli/opencli.h>

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ocl {

enum class FlowControl { None, Break, Continue };

struct BuiltinDef;

/*
 * Full shell runtime.  The public C ABI wraps a single Runtime instance;
 * command substitution creates a short-lived copy (subshell).
 */
class Runtime {
public:
    Runtime();

    // ---- Output -----------------------------------------------------------
    void writeRaw(std::string_view data);
    std::string errorText(std::string_view msg) const;
    std::string dim(std::string_view text) const;
    std::string success(std::string_view text) const;

    // ---- State ------------------------------------------------------------
    std::string cwd;
    std::map<std::string, std::string> vars;   // shell variables (not exported unless also in env)
    std::map<std::string, std::string> env;    // exported environment
    std::map<std::string, std::string> aliases;
    std::vector<std::string> params;           // positional parameters: [0] = $0, [1] = $1 ...
    std::vector<std::string> history;
    std::string historyFile;
    Theme theme;
    bool color = true;
    int width = 80;
    int lastStatus = 0;
    bool exitRequested = false;
    int exitCode = 0;
    FlowControl control = FlowControl::None;
    int loopDepth = 0;
    bool subshell = false;
    bool directExternal = true; // allow inheriting the console for a lone external command
    int expansionDepth = 0;
    std::string lastError;

    // ---- Variables and environment ---------------------------------------
    std::string getVar(std::string_view name) const;
    std::string getVar(std::string_view name, const std::map<std::string, std::string>& overrides) const;
    void setVar(const std::string& name, const std::string& value, bool inheritExport = true);
    void exportVar(const std::string& name, const std::string& value);
    void unsetVar(const std::string& name);
    std::string getEnv(std::string_view name) const;
    bool hasEnv(std::string_view name) const;
    void setEnv(const std::string& name, const std::string& value);
    void unsetEnv(const std::string& name);
    std::map<std::string, std::string> sortedEnv(const std::map<std::string, std::string>& overrides = {}) const;
    std::vector<std::pair<std::string, std::string>> sortedVars() const;

    // ---- Filesystem -------------------------------------------------------
    bool changeDirectory(std::string_view path, std::string& error);
    std::string currentDirectory() const;
    std::string resolvePath(std::string_view path) const;

    // ---- History ----------------------------------------------------------
    void addHistory(const std::string& line);
    void clearHistory();
    void loadHistoryFile(const std::string& path);
    void saveHistoryFile();
    void setHistoryFile(const std::string& path);

    // ---- Execution --------------------------------------------------------
    void setLastError(const std::string& message);
    int execute(std::string_view source);
    int executeFile(std::string_view path);
    int runBlock(const Block& block);
    int runStatement(const Statement& st, const std::string* input, bool capture, std::string* captured);
    int runChain(const std::vector<ChainItem>& chain, const std::string* input, bool capture, std::string* captured);
    int runPipeline(const Pipeline& pipe, const std::string* input, bool capture, std::string* captured);

    // Expand one raw lexer Word. splitAndGlob=false is used for assignments and redirection targets.
    bool expandWord(const std::string& raw, bool splitAndGlob, std::vector<std::string>& out, std::string& error);

    // ---- Introspection / UI ----------------------------------------------
    std::string prompt() const;
    const BuiltinDef* findBuiltin(std::string_view name) const;
    std::string builtinNames() const;
    std::string actionNames() const;
    std::string completeLine(const std::string& line, int cursor, int& replaceStart, int& replaceEnd) const;
    std::string themeName() const { return theme.name; }

    // Callback installation used by the C API.
    ocl_write_callback callback = nullptr;
    void* callbackUser = nullptr;

    // Cached strings returned through the C ABI (owned by the runtime).
    std::string cachePrompt_, cacheComplete_, cacheBuiltins_, cacheActions_, cacheTheme_, cacheCwd_, cacheErr_;

private:
    static void captureCallback(const char* data, size_t length, void* user);
    std::unique_ptr<Runtime> makeSubshell(std::string* capture) const;
    bool expandDollar(const std::string& raw, size_t& i, bool splitAndGlob, bool quoted,
                      std::vector<std::pair<std::string, bool>>& fields, std::string& cur, bool& hasField,
                      bool& curGlob, std::string& error);
    std::string commandSubstitution(const std::string& source, bool& ok, std::string& error);
    std::string expandDollarBraced(const std::string& expr, bool quoted);
};

} // namespace ocl
