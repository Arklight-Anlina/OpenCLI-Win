#include "jsonfmt.hpp"

#include "utf8.hpp"

#include <memory>
#include <vector>

namespace ocl {

namespace {

struct JsonNode {
    enum Kind { Object, Array, String, Number, Keyword } kind = Keyword;
    std::string raw; // scalar token (with quotes for String)
    std::vector<std::pair<std::string, std::unique_ptr<JsonNode>>> members;
    std::vector<std::unique_ptr<JsonNode>> elements;
};

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : src_(src) {
        if (startsWith(src_, "\xEF\xBB\xBF")) pos_ = 3;
    }

    std::unique_ptr<JsonNode> parse(std::string& error) {
        skipWs();
        auto node = parseValue(0, error);
        if (!node) return nullptr;
        skipWs();
        if (pos_ < src_.size()) {
            error = makeError("unexpected trailing characters");
            return nullptr;
        }
        return node;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;

    std::string makeError(const std::string& message) const {
        size_t line = 1, col = 1;
        for (size_t i = 0; i < pos_ && i < src_.size(); ++i) {
            if (src_[i] == '\n') { ++line; col = 1; }
            else ++col;
        }
        return "JSON error at line " + std::to_string(line) + ", column " + std::to_string(col) + ": " + message;
    }

    void skipWs() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    std::unique_ptr<JsonNode> fail(const std::string& msg, std::string& error) {
        error = makeError(msg);
        return nullptr;
    }

    bool parseStringToken(std::string& token, std::string& error) {
        if (pos_ >= src_.size() || src_[pos_] != '"') { error = makeError("expected string"); return false; }
        size_t start = pos_++;
        while (pos_ < src_.size()) {
            unsigned char c = static_cast<unsigned char>(src_[pos_]);
            if (c == '"') {
                ++pos_;
                token = std::string(src_.substr(start, pos_ - start));
                return true;
            }
            if (c < 0x20) { error = makeError("unescaped control character in string"); return false; }
            if (c == '\\') {
                ++pos_;
                if (pos_ >= src_.size()) { error = makeError("unterminated escape sequence"); return false; }
                char e = src_[pos_++];
                if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' || e == 'n' || e == 'r' || e == 't')
                    continue;
                if (e == 'u') {
                    for (int k = 0; k < 4; ++k) {
                        if (pos_ >= src_.size() || !std::isxdigit(static_cast<unsigned char>(src_[pos_]))) {
                            error = makeError("invalid \\u escape (four hex digits required)");
                            return false;
                        }
                        ++pos_;
                    }
                    continue;
                }
                error = makeError(std::string("invalid escape sequence \\") + e);
                return false;
            }
            ++pos_;
        }
        pos_ = start;
        error = makeError("unterminated string");
        return false;
    }

    static bool isNumberStart(char c) { return c == '-' || (c >= '0' && c <= '9'); }

    bool parseNumberToken(std::string& token, std::string& error) {
        size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) { error = makeError("incomplete number"); return false; }
        if (src_[pos_] == '0') {
            ++pos_;
            if (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                error = makeError("leading zeros are not allowed in JSON numbers");
                return false;
            }
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        } else {
            error = makeError("invalid number");
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                error = makeError("expected digits after decimal point");
                return false;
            }
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                error = makeError("expected digits in exponent");
                return false;
            }
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        token = std::string(src_.substr(start, pos_ - start));
        return true;
    }

    std::unique_ptr<JsonNode> parseValue(int depth, std::string& error) {
        if (depth > 256) return fail("maximum nesting depth exceeded", error);
        skipWs();
        if (pos_ >= src_.size()) return fail("unexpected end of input", error);
        char c = src_[pos_];
        auto node = std::make_unique<JsonNode>();
        if (c == '{') {
            node->kind = JsonNode::Object;
            ++pos_;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return node; }
            while (true) {
                skipWs();
                std::string key;
                if (!parseStringToken(key, error)) return nullptr;
                skipWs();
                if (pos_ >= src_.size() || src_[pos_] != ':') return fail("expected ':' after object key", error);
                ++pos_;
                auto value = parseValue(depth + 1, error);
                if (!value) return nullptr;
                node->members.emplace_back(std::move(key), std::move(value));
                skipWs();
                if (pos_ >= src_.size()) return fail("unterminated object", error);
                if (src_[pos_] == ',') {
                    ++pos_;
                    skipWs();
                    if (pos_ < src_.size() && src_[pos_] == '}') return fail("trailing comma in object", error);
                    continue;
                }
                if (src_[pos_] == '}') { ++pos_; return node; }
                return fail("expected ',' or '}' in object", error);
            }
        }
        if (c == '[') {
            node->kind = JsonNode::Array;
            ++pos_;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return node; }
            while (true) {
                auto value = parseValue(depth + 1, error);
                if (!value) return nullptr;
                node->elements.push_back(std::move(value));
                skipWs();
                if (pos_ >= src_.size()) return fail("unterminated array", error);
                if (src_[pos_] == ',') {
                    ++pos_;
                    skipWs();
                    if (pos_ < src_.size() && src_[pos_] == ']') return fail("trailing comma in array", error);
                    continue;
                }
                if (src_[pos_] == ']') { ++pos_; return node; }
                return fail("expected ',' or ']' in array", error);
            }
        }
        if (c == '"') {
            node->kind = JsonNode::String;
            if (!parseStringToken(node->raw, error)) return nullptr;
            return node;
        }
        if (isNumberStart(c)) {
            node->kind = JsonNode::Number;
            if (!parseNumberToken(node->raw, error)) return nullptr;
            return node;
        }
        if (src_.substr(pos_, 4) == "true") { node->kind = JsonNode::Keyword; node->raw = "true"; pos_ += 4; return node; }
        if (src_.substr(pos_, 5) == "false") { node->kind = JsonNode::Keyword; node->raw = "false"; pos_ += 5; return node; }
        if (src_.substr(pos_, 4) == "null") { node->kind = JsonNode::Keyword; node->raw = "null"; pos_ += 4; return node; }
        return fail("unexpected character", error);
    }
};

void formatNode(const JsonNode& node, int indent, int depth, const JsonFormatOptions& opt, const Theme& th,
                std::string& out) {
    auto push = [&](std::string_view text, const Style& st) { out += paint(text, st, opt.color); };
    auto newline = [&](int level) {
        if (opt.compact) return;
        out.push_back('\n');
        out.append(static_cast<size_t>(indent * level), ' ');
    };
    Style punct = fg(th.muted);
    switch (node.kind) {
    case JsonNode::Object: {
        if (node.members.empty()) { push("{}", punct); break; }
        push("{", punct);
        for (size_t i = 0; i < node.members.size(); ++i) {
            if (i) push(",", punct);
            newline(depth + 1);
            push(node.members[i].first, fg(th.key, true));
            push(opt.compact ? ":" : ": ", punct);
            formatNode(*node.members[i].second, indent, depth + 1, opt, th, out);
        }
        newline(depth);
        push("}", punct);
        break;
    }
    case JsonNode::Array: {
        if (node.elements.empty()) { push("[]", punct); break; }
        push("[", punct);
        for (size_t i = 0; i < node.elements.size(); ++i) {
            if (i) push(",", punct);
            newline(depth + 1);
            formatNode(*node.elements[i], indent, depth + 1, opt, th, out);
        }
        newline(depth);
        push("]", punct);
        break;
    }
    case JsonNode::String: push(node.raw, fg(th.stringLit)); break;
    case JsonNode::Number: push(node.raw, fg(th.numberLit)); break;
    case JsonNode::Keyword: push(node.raw, fg(th.keyword, true)); break;
    }
}

} // namespace

bool formatJson(std::string_view input, const JsonFormatOptions& options, std::string& output, std::string& error) {
    output.clear();
    error.clear();
    JsonParser parser(input);
    auto root = parser.parse(error);
    if (!root) return false;
    const Theme& th = options.theme ? *options.theme : themeByName("aurora");
    formatNode(*root, 2, 0, options, th, output);
    output.push_back('\n');
    return true;
}

} // namespace ocl
