#pragma once

#include <string>
#include <string_view>

namespace ocl {

struct Color {
    int r = 255, g = 255, b = 255;
};

struct Style {
    bool hasFg = false;
    Color fg;
    bool bold = false;
    bool dim = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
};

struct Theme {
    std::string name;
    Color accent, accent2, success, warn, error, info, muted;
    Color code, stringLit, numberLit, keyword, key;
};

const Theme& themeByName(std::string_view name); // falls back to aurora
bool themeExists(std::string_view name);
std::string themeNames(); // comma separated

Style fg(Color c, bool bold = false);
Style operator|(Style a, const Style& b);
Style bold(Style s);
Style dim(Style s);
Style italic(Style s);
Style underline(Style s);
Style strike(Style s);

std::string sgr(const Style& s, bool color); // opening escapes, empty if plain
extern const char* kReset;
std::string paint(std::string_view text, const Style& s, bool color);
std::string paint(std::string_view text, Color c, bool color, bool isBold = false);

std::string fgSeq(Color c);
std::string resetSeq();
std::string colorize256(int index);
std::string gradientText(std::string_view text, Color a, Color b, bool color);

} // namespace ocl
