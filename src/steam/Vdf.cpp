// SPDX-License-Identifier: GPL-3.0-or-later
#include "steam/Vdf.h"
#include "core/Error.h"
#include "core/Text.h"

namespace ocim {
namespace {

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    void parseInto(VdfNode& node, bool nested, int depth = 0) {
        if (depth > 64) throw FormatError("VDF: nesting too deep");
        for (;;) {
            skipSpace();
            if (pos_ >= s_.size()) {
                if (nested) throw FormatError("VDF: missing '}'");
                return;
            }
            if (s_[pos_] == '}') {
                if (!nested) throw FormatError("VDF: unexpected '}'");
                ++pos_;
                return;
            }
            std::string key = token();
            skipSpace();
            if (pos_ >= s_.size()) throw FormatError("VDF: key without a value");
            VdfNode child;
            if (s_[pos_] == '{') {
                ++pos_;
                parseInto(child, true, depth + 1);
            } else if (s_[pos_] == '}') {
                throw FormatError("VDF: key without a value");
            } else {
                child.value = token();
            }
            node.children.emplace_back(std::move(key), std::move(child));
        }
    }

private:
    static bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

    void skipSpace() {
        while (pos_ < s_.size()) {
            if (isSpace(s_[pos_])) ++pos_;
            else if (s_.substr(pos_, 2) == "//")
                while (pos_ < s_.size() && s_[pos_] != '\n') ++pos_;
            else break;
        }
    }

    std::string token() {
        std::string out;
        if (s_[pos_] != '"') {
            while (pos_ < s_.size() && !isSpace(s_[pos_]) && s_[pos_] != '{' && s_[pos_] != '}' && s_[pos_] != '"')
                out += s_[pos_++];
            return out;
        }
        ++pos_;
        while (pos_ < s_.size() && s_[pos_] != '"') {
            char c = s_[pos_++];
            if (c == '\\' && pos_ < s_.size()) {
                c = s_[pos_++];
                if (c == 'n') c = '\n';
                else if (c == 't') c = '\t';
            }
            out += c;
        }
        if (pos_ >= s_.size()) throw FormatError("VDF: unterminated string");
        ++pos_;
        return out;
    }

    std::string_view s_;
    std::size_t pos_ = 0;
};

} // namespace

const VdfNode* VdfNode::find(std::string_view key) const {
    const std::string wanted = toLower(key);
    for (const auto& [k, child] : children)
        if (toLower(k) == wanted) return &child;
    return nullptr;
}

std::string VdfNode::text(std::string_view key) const {
    const VdfNode* n = find(key);
    return n ? n->value : std::string();
}

VdfNode VdfNode::parse(std::string_view source) {
    if (source.substr(0, 3) == "\xEF\xBB\xBF") source.remove_prefix(3);
    VdfNode root;
    Parser(source).parseInto(root, false);
    return root;
}

} // namespace ocim
