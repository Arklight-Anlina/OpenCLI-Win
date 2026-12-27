#pragma once

#include <map>
#include <string>
#include <vector>

namespace ocl {

struct ExternalRun {
    int status = 127;
    bool launched = false;
};

/*
 * Resolve an executable (PATH + PATHEXT) without running it.
 * Returns an empty string if not found.
 */
std::string resolveExecutable(const std::string& name, const std::map<std::string, std::string>& env,
                              const std::string& cwd);

/* Run a child process, capturing stdout/stderr. env is the complete child environment. */
ExternalRun runExternalCapture(const std::vector<std::string>& args, const std::map<std::string, std::string>& env,
                               const std::string& cwd, bool hasInput, const std::string* input, std::string& out,
                               std::string& err);

/* Run a child process attached to the current console (interactive tools, REPLs, pagers). */
ExternalRun runExternalPassthrough(const std::vector<std::string>& args, const std::map<std::string, std::string>& env,
                                   const std::string& cwd, std::string& err);

} // namespace ocl
