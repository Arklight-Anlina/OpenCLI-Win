#pragma once

#include "runtime.hpp"

#include <map>
#include <string>
#include <vector>

namespace ocl {

struct BuiltinDef {
    const char* name;
    const char* category;
    const char* usage;
    const char* summary;
    int (*fn)(struct Invocation&);
};

struct Invocation {
    Runtime& rt;
    const std::vector<std::string>& args;
    const std::string& input;
    const std::map<std::string, std::string>& envOverrides;
    bool color = true; // safe to emit ANSI: final stage, not captured, not redirected
    std::string& out;
    std::string& err;

    std::string getVar(std::string_view name) const { return rt.getVar(name, envOverrides); }
};

const std::vector<BuiltinDef>& builtinRegistry();
const BuiltinDef* findBuiltinDef(std::string_view name);

} // namespace ocl
