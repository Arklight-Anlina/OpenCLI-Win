#include "theme.hpp"

#include <sstream>

namespace ocl {

const char* kReset = "\x1b[0m";

static Theme makeAurora() {
    Theme t;
    t.name = "aurora";
    t.accent = {125, 211, 252};
    t.accent2 = {192, 132, 252};
    t.success = {74, 222, 128};
    t.warn = {251, 191, 36};
    t.error = {251, 113, 133};
    t.info = {56, 189, 248};
    t.muted = {148, 163, 184};
    t.code = {253, 224, 71};
    t.stringLit = {134, 239, 172};
    t.numberLit = {253, 186, 116};
    t.keyword = {244, 114, 182};
    t.key = {125, 211, 252};
    return t;
}

static Theme makeEmber() {
    Theme t;
    t.name = "ember";
    t.accent = {251, 146, 60};
    t.accent2 = {244, 114, 182};
    t.success = {163, 230, 53};
    t.warn = {250, 204, 21};
    t.error = {248, 113, 113};
    t.info = {251, 191, 36};
    t.muted = {168, 162, 158};
    t.code = {253, 230, 138};
    t.stringLit = {190, 242, 100};
    t.numberLit = {253, 186, 116};
    t.keyword = {251, 113, 133};
    t.key = {253, 186, 116};
    return t;
}

static Theme makeMono() {
    Theme t;
    t.name = "mono";
    t.accent = {235, 235, 235};
    t.accent2 = {200, 200, 200};
    t.success = {185, 185, 185};
    t.warn = {225, 225, 225};
    t.error = {255, 255, 255};
    t.info = {200, 200, 200};
    t.muted = {130, 130, 130};
    t.code = {215, 215, 215};
    t.stringLit = {200, 200, 200};
    t.numberLit = {220, 220, 220};
    t.keyword = {245, 245, 245};
    t.key = {225, 225, 225};
    return t;
}

const Theme& themeByName(std::string_view name) {
    static const Theme aurora = makeAurora();
    static const Theme ember = makeEmber();
    static const Theme mono = makeMono();
    if (name == "ember") return ember;
    if (name == "mono") return mono;
    return aurora;
}

bool themeExists(std::string_view name) {
    return name == "aurora" || name == "ember" || name == "mono";
}

std::string themeNames() {
    return "aurora, ember, mono";
}

Style fg(Color c, bool isBold) {
    Style s;
    s.hasFg = true;
    s.fg = c;
    s.bold = isBold;
    return s;
}

Style operator|(Style a, const Style& b) {
    if (b.hasFg) { a.hasFg = true; a.fg = b.fg; }
    a.bold = a.bold || b.bold;
    a.dim = a.dim || b.dim;
    a.italic = a.italic || b.italic;
    a.underline = a.underline || b.underline;
    a.strike = a.strike || b.strike;
    return a;
}

Style bold(Style s) { s.bold = true; return s; }
Style dim(Style s) { s.dim = true; return s; }
Style italic(Style s) { s.italic = true; return s; }
Style underline(Style s) { s.underline = true; return s; }
Style strike(Style s) { s.strike = true; return s; }

std::string sgr(const Style& s, bool color) {
    if (!color) return {};
    std::string out = "\x1b[0";
    if (s.bold) out += ";1";
    if (s.dim) out += ";2";
    if (s.italic) out += ";3";
    if (s.underline) out += ";4";
    if (s.strike) out += ";9";
    if (s.hasFg) {
        out += ";38;2;" + std::to_string(s.fg.r) + ";" + std::to_string(s.fg.g) + ";" + std::to_string(s.fg.b);
    }
    out += "m";
    return out;
}

std::string paint(std::string_view text, const Style& s, bool color) {
    if (!color || text.empty()) return std::string(text);
    return sgr(s, true) + std::string(text) + kReset;
}

std::string paint(std::string_view text, Color c, bool color, bool isBold) {
    return paint(text, fg(c, isBold), color);
}

std::string fgSeq(Color c) {
    return "\x1b[38;2;" + std::to_string(c.r) + ";" + std::to_string(c.g) + ";" + std::to_string(c.b) + "m";
}

std::string resetSeq() { return kReset; }

std::string colorize256(int index) {
    return "\x1b[38;5;" + std::to_string(index) + "m";
}

std::string gradientText(std::string_view text, Color a, Color b, bool color) {
    if (!color) return std::string(text);
    std::string out;
    size_t n = text.empty() ? 0 : text.size() - 1;
    for (size_t i = 0; i < text.size(); ++i) {
        double t = n ? static_cast<double>(i) / static_cast<double>(n) : 0.0;
        Color c{static_cast<int>(a.r + (b.r - a.r) * t), static_cast<int>(a.g + (b.g - a.g) * t),
                static_cast<int>(a.b + (b.b - a.b) * t)};
        out += fgSeq(c);
        out.push_back(text[i]);
    }
    out += kReset;
    return out;
}

} // namespace ocl
