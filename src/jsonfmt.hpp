#pragma once

#include "theme.hpp"

#include <string>
#include <string_view>

namespace ocl {

struct JsonFormatOptions {
    bool color = true;
    bool compact = false;
    const Theme* theme = nullptr;
};

/* Parse and pretty-print JSON. Returns false with a line/column diagnostic on failure. */
bool formatJson(std::string_view input, const JsonFormatOptions& options, std::string& output, std::string& error);

} // namespace ocl
