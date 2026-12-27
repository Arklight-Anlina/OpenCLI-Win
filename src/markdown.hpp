#pragma once

#include "theme.hpp"

#include <string>
#include <string_view>

namespace ocl {

struct MarkdownOptions {
    int width = 80;
    bool color = true;
    const Theme* theme = nullptr; // defaults to aurora
};

/* Render GitHub-flavoured Markdown to ANSI-styled terminal text (or plain text). */
std::string renderMarkdown(std::string_view source, const MarkdownOptions& options);

/* Exposed for the /json command and tests. */
std::string highlightJsonLine(std::string_view code, const Theme& theme, bool color);

} // namespace ocl
