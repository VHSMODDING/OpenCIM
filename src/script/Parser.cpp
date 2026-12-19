// SPDX-License-Identifier: GPL-3.0-or-later
#include "script/Parser.h"

#include <array>
#include <cctype>
#include <cstdlib>
#include <utility>

namespace ocim::script {
namespace {

using Kind = Node::Kind;
using Op = Node::Op;

struct Token {
    enum class Type : std::uint8_t { End, Identifier, Variable, Int, Float, String, Punct } type = Type::End;
    std::string text;
    std::int64_t integer = 0;
    double real = 0;
    int line = 1;
};

class Lexer {
public:
    Lexer(std::string_view src, const std::string& path) : src_(src), path_(path) {
        if (src_.starts_with("\xEF\xBB\xBF")) at_ = 3; // UTF-8 mark of some translations
    }

    std::vector<Token> run() {
        std::vector<Token> out;
        for (;;) {
            skipSpace();
            Token t;
            t.line = line_;
            if (at_ >= src_.size()) {
                out.push_back(t);
                return out;
            }
            const char c = src_[at_];
            if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                t.type = Token::Type::Identifier;
                t.text = word();
            } else if (c == '$') {
                ++at_;
                t.type = Token::Type::Variable;
                t.text = "$" + word();
            } else if (std::isdigit(static_cast<unsigned char>(c))) {
                number(t);
            } else if (c == '"') {
                t.type = Token::Type::String;
                t.text = quoted('"');
            } else if (c == '\'') {
                const std::string s = quoted('\'');
                t.type = Token::Type::Int;
                t.integer = s.empty() ? 0 : static_cast<unsigned char>(s[0]);
            } else {
                t.type = Token::Type::Punct;
                t.text = punct();
            }
            out.push_back(std::move(t));
        }
    }

private:
    [[noreturn]] void fail(const std::string& what) const { throw ParseError(path_, line_, what); }

    void skipSpace() {
        while (at_ < src_.size()) {
            const char c = src_[at_];
            if (c == '\n') {
                ++line_;
                ++at_;
            } else if (std::isspace(static_cast<unsigned char>(c)) || c == '\0') {
                ++at_;
            } else if (c == '/' && at_ + 1 < src_.size() && src_[at_ + 1] == '/') {
                while (at_ < src_.size() && src_[at_] != '\n') ++at_;
            } else if (c == '/' && at_ + 1 < src_.size() && src_[at_ + 1] == '*') {
                at_ += 2;
                while (at_ + 1 < src_.size() && !(src_[at_] == '*' && src_[at_ + 1] == '/')) line_ += src_[at_++] == '\n';
                at_ += 2;
            } else {
                break;
            }
        }
    }

    std::string word() {
        const std::size_t start = at_;
        while (at_ < src_.size() && (std::isalnum(static_cast<unsigned char>(src_[at_])) || src_[at_] == '_')) ++at_;
        return std::string(src_.substr(start, at_ - start));
    }

    void number(Token& t) {
        const std::size_t start = at_;
        if (src_[at_] == '0' && at_ + 1 < src_.size() && (src_[at_ + 1] == 'x' || src_[at_ + 1] == 'X')) {
            at_ += 2;
            while (at_ < src_.size() && std::isxdigit(static_cast<unsigned char>(src_[at_]))) ++at_;
            t.type = Token::Type::Int;
            t.integer = static_cast<std::int64_t>(std::strtoull(std::string(src_.substr(start + 2, at_ - start - 2)).c_str(), nullptr, 16));
            return;
        }
        while (at_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[at_]))) ++at_;
        bool real = false;
        if (at_ + 1 < src_.size() && src_[at_] == '.' && std::isdigit(static_cast<unsigned char>(src_[at_ + 1]))) {
            real = true;
            ++at_;
            while (at_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[at_]))) ++at_;
        }
        if (at_ < src_.size() && (src_[at_] == 'e' || src_[at_] == 'E') && at_ + 1 < src_.size() &&
            (std::isdigit(static_cast<unsigned char>(src_[at_ + 1])) || src_[at_ + 1] == '-' || src_[at_ + 1] == '+')) {
            real = true;
            at_ += 2;
            while (at_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[at_]))) ++at_;
        }
        const std::string text(src_.substr(start, at_ - start));
        if (real) {
            t.type = Token::Type::Float;
            t.real = std::strtod(text.c_str(), nullptr);
        } else {
            t.type = Token::Type::Int;
            t.integer = static_cast<std::int64_t>(std::strtoull(text.c_str(), nullptr, 10));
        }
        if (at_ < src_.size() && (src_[at_] == 'f' || src_[at_] == 'F')) ++at_; // 1.0f
    }

    std::string quoted(char quote) {
        ++at_;
        std::string s;
        while (at_ < src_.size() && src_[at_] != quote) {
            char c = src_[at_++];
            if (c == '\n') ++line_;
            if (c == '\\' && at_ < src_.size()) {
                const char e = src_[at_++];
                c = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == '0' ? '\0' : e;
            }
            s += c;
        }
        if (at_ >= src_.size()) fail("unterminated string");
        ++at_;
        return s;
    }

    std::string punct() {
        static constexpr std::array<std::string_view, 22> kLong = {"<<=", ">>=", "::", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
                                                                   "++", "--", "+=", "-=", "*=", "/=", "%=", "|=", "&=", "^=", "=>"};
        for (const std::string_view p : kLong)
            if (src_.substr(at_, p.size()) == p) {
                at_ += p.size();
                return std::string(p);
            }
        const char c = src_[at_];
        if (std::string_view("{}()[];,.=+-*/%<>!&|^~?:#@").find(c) == std::string_view::npos) fail(std::string("unexpected character '") + c + "'");
        ++at_;
        return std::string(1, c);
    }

    std::string_view src_;
    const std::string& path_;
    std::size_t at_ = 0;
    int line_ = 1;
};

class Parser {
public:
    Parser(std::vector<Token> tokens, std::string path) : tokens_(std::move(tokens)), path_(std::move(path)) {}

    Program run() {
        Program p;
        p.path = path_;
        while (!atEnd()) p.statements.push_back(statement());
        return p;
    }

private:
    const Token& peek(std::size_t ahead = 0) const { return tokens_[std::min(at_ + ahead, tokens_.size() - 1)]; }
    bool atEnd() const { return peek().type == Token::Type::End; }
    bool is(std::string_view punct, std::size_t ahead = 0) const { return peek(ahead).type == Token::Type::Punct && peek(ahead).text == punct; }
    bool isWord(std::string_view w, std::size_t ahead = 0) const { return peek(ahead).type == Token::Type::Identifier && peek(ahead).text == w; }
    const Token& next() { return tokens_[std::min(at_++, tokens_.size() - 1)]; }
    bool accept(std::string_view punct) {
        if (!is(punct)) return false;
        ++at_;
        return true;
    }
    [[noreturn]] void fail(const std::string& what) const {
        const Token& t = peek();
        throw ParseError(path_, t.line, what + (t.type == Token::Type::End ? " at the end" : " near '" + t.text + "'"));
    }
    void expect(std::string_view punct) {
        if (!accept(punct)) fail("expected '" + std::string(punct) + "'");
    }
    NodePtr make(Kind k) const { return std::make_unique<Node>(k, peek().line); }
    /// After an expression statement: ';', which a closing brace may stand for.
    void endStatement() {
        if (accept(";")) return;
        if (at_ > 0 && tokens_[at_ - 1].type == Token::Type::Punct && tokens_[at_ - 1].text == "}") return;
        if (is("}") || atEnd()) return; // a last statement without ';'
        fail("expected ';'");
    }

    NodePtr block() {
        NodePtr b = make(Kind::Block);
        expect("{");
        while (!is("}")) {
            if (atEnd()) fail("expected '}'");
            b->kids.push_back(statement());
        }
        ++at_;
        return b;
    }

    NodePtr parenthesised() {
        expect("(");
        const int saved = std::exchange(ternary_, 0);
        NodePtr e = expression();
        ternary_ = saved;
        expect(")");
        return e;
    }

    NodePtr statement() {
        const Token& t = peek();
        if (t.type == Token::Type::Punct) {
            if (t.text == "{") return block();
            if (t.text == ";") {
                NodePtr e = make(Kind::Empty);
                ++at_;
                return e;
            }
        }
        if (t.type == Token::Type::Identifier) {
            const std::string& w = t.text;
            if (w == "if") {
                NodePtr n = make(Kind::If);
                ++at_;
                n->kids.push_back(parenthesised());
                n->kids.push_back(statement());
                if (isWord("else")) {
                    ++at_;
                    n->kids.push_back(statement());
                }
                return n;
            }
            if (w == "while") {
                NodePtr n = make(Kind::While);
                ++at_;
                n->kids.push_back(parenthesised());
                n->kids.push_back(statement());
                return n;
            }
            if (w == "do") {
                NodePtr n = make(Kind::DoWhile);
                ++at_;
                n->kids.push_back(statement());
                if (!isWord("while")) fail("expected 'while'");
                ++at_;
                n->kids.push_back(parenthesised());
                accept(";");
                return n;
            }
            if (w == "for") {
                NodePtr n = make(Kind::For);
                ++at_;
                expect("(");
                const int saved = std::exchange(ternary_, 0);
                for (int part = 0; part < 3; ++part) {
                    const std::string_view end = part < 2 ? ";" : ")";
                    if (is(end)) n->kids.push_back(nullptr);
                    else n->kids.push_back(expression());
                    expect(end);
                }
                ternary_ = saved;
                n->kids.push_back(statement());
                return n;
            }
            if (w == "loop") {
                NodePtr n = make(Kind::Loop);
                ++at_;
                n->kids.push_back(statement());
                return n;
            }
            if (w == "foreach" || w == "foreach_reverse" || w == "with") {
                NodePtr n = make(w == "with" ? Kind::With : Kind::Foreach);
                if (w == "foreach_reverse") n->text = "reverse";
                ++at_;
                n->kids.push_back(parenthesised());
                n->kids.push_back(statement());
                return n;
            }
            if (w == "function" && peek(1).type == Token::Type::Identifier) return function();
            if (w == "event") return event();
            if (w == "return") {
                NodePtr n = make(Kind::Return);
                ++at_;
                if (!is(";") && !is("}")) n->kids.push_back(expression());
                endStatement();
                return n;
            }
            if (w == "break" || w == "continue") {
                NodePtr n = make(w == "break" ? Kind::Break : Kind::Continue);
                ++at_;
                endStatement();
                return n;
            }
            static constexpr std::array<std::pair<std::string_view, Kind>, 8> kWithValue = {
                std::pair{"delete", Kind::Delete}, {"echo", Kind::Echo},     {"wait", Kind::Wait},     {"wait_until", Kind::WaitUntil},
                {"pause", Kind::Pause},            {"resume", Kind::Resume}, {"global", Kind::Global}, {"local", Kind::Local}};
            for (const auto& [word, kind] : kWithValue) {
                // "pause" and the others are also method names: only a keyword when a value follows.
                if (w != word || is("(", 1) || is("=", 1) || is(";", 1)) continue;
                // `delete .$x` deletes a member of the current object.
                if (is(".", 1) && kind != Kind::Delete && kind != Kind::Echo) continue;
                NodePtr n = make(kind);
                ++at_;
                if (kind == Kind::Global || kind == Kind::Local) {
                    n->kids.push_back(statement());
                    return n;
                }
                n->kids.push_back(expression());
                endStatement();
                return n;
            }
        }
        NodePtr n = make(Kind::ExpressionStatement);
        n->kids.push_back(expression());
        endStatement();
        return n;
    }

    void parameters(Node& n, std::vector<NodePtr>& defaults) {
        expect("(");
        while (!accept(")")) {
            if (peek().type != Token::Type::Variable) fail("expected a parameter");
            n.params.push_back(next().text);
            if (accept("=")) defaults.push_back(assignment());
            else defaults.push_back(nullptr);
            if (!is(")")) expect(",");
        }
    }

    NodePtr function() {
        NodePtr n = make(Kind::Function);
        ++at_;
        n->text = next().text;
        std::vector<NodePtr> defaults;
        parameters(*n, defaults);
        n->kids.push_back(statement());
        for (auto& d : defaults) n->kids.push_back(std::move(d));
        return n;
    }

    NodePtr event() {
        NodePtr n = make(Kind::Event);
        ++at_;
        // The object and the event's name: a chain of members ending before "::".
        NodePtr target = postfix(true);
        NodePtr object;
        if (target->kind == Kind::Member) {
            n->text = target->text;
            object = std::move(target->kids[0]);
        } else if (target->kind == Kind::ImplicitMember || target->kind == Kind::Identifier) {
            n->text = target->text;
        } else {
            fail("expected an event name");
        }
        expect("::");
        n->kids.push_back(std::move(object));
        if (accept("[")) {
            n->kids.push_back(expression());
            expect("]");
        } else {
            n->kids.push_back(nullptr);
        }
        std::vector<NodePtr> defaults;
        parameters(*n, defaults);
        n->kids.push_back(statement());
        return n;
    }

    NodePtr expression() { return assignment(); }

    NodePtr assignment() {
        NodePtr left = conditional();
        static constexpr std::array<std::pair<std::string_view, Op>, 11> kAssign = {
            std::pair{"=", Op::None},         {"+=", Op::Add},          {"-=", Op::Subtract},  {"*=", Op::Multiply},
            {"/=", Op::Divide},               {"%=", Op::Modulo},       {"|=", Op::BitOr},     {"&=", Op::BitAnd},
            {"^=", Op::BitXor},               {"<<=", Op::ShiftLeft},   {">>=", Op::ShiftRight}};
        for (const auto& [text, op] : kAssign)
            if (is(text)) {
                NodePtr n = make(Kind::Assign);
                ++at_;
                n->op = op;
                n->kids.push_back(std::move(left));
                n->kids.push_back(assignment());
                return n;
            }
        return left;
    }

    NodePtr conditional() {
        NodePtr c = binary(0);
        if (is("?")) {
            NodePtr n = make(Kind::Ternary);
            ++at_;
            ++ternary_;
            NodePtr yes = assignment();
            --ternary_;
            expect(":");
            n->kids.push_back(std::move(c));
            n->kids.push_back(std::move(yes));
            n->kids.push_back(assignment());
            return n;
        }
        if (ternary_ == 0 && is(":")) {
            NodePtr n = make(Kind::Default);
            ++at_;
            n->kids.push_back(std::move(c));
            n->kids.push_back(conditional());
            return n;
        }
        return c;
    }

    /// Binary operators by precedence, loosest first.
    NodePtr binary(int level) {
        struct Level { std::array<std::pair<std::string_view, Op>, 4> ops; };
        static const std::array<Level, 10> kLevels = {{
            {{{{"||", Op::Or}}}},
            {{{{"&&", Op::And}}}},
            {{{{"|", Op::BitOr}}}},
            {{{{"^", Op::BitXor}}}},
            {{{{"&", Op::BitAnd}}}},
            {{{{"==", Op::Equal}, {"!=", Op::NotEqual}}}},
            {{{{"<", Op::Less}, {"<=", Op::LessEqual}, {">", Op::Greater}, {">=", Op::GreaterEqual}}}},
            {{{{"<<", Op::ShiftLeft}, {">>", Op::ShiftRight}}}},
            {{{{"+", Op::Add}, {"-", Op::Subtract}}}},
            {{{{"*", Op::Multiply}, {"/", Op::Divide}, {"%", Op::Modulo}}}},
        }};
        if (level == static_cast<int>(kLevels.size())) return unary();
        NodePtr left = binary(level + 1);
        for (;;) {
            Op found = Op::None;
            for (const auto& [text, op] : kLevels[static_cast<std::size_t>(level)].ops)
                if (!text.empty() && is(text)) found = op;
            if (found == Op::None) return left;
            NodePtr n = make(Kind::Binary);
            ++at_;
            n->op = found;
            n->kids.push_back(std::move(left));
            n->kids.push_back(binary(level + 1));
            left = std::move(n);
        }
    }

    NodePtr unary() {
        static constexpr std::array<std::pair<std::string_view, Op>, 8> kUnary = {
            std::pair{"!", Op::Not}, {"-", Op::Negate},     {"~", Op::Complement}, {"++", Op::Increment},
            {"--", Op::Decrement},   {"#", Op::Length},     {"@", Op::Reference},  {"+", Op::None}};
        for (const auto& [text, op] : kUnary)
            if (is(text)) {
                ++at_;
                if (op == Op::None) return unary();
                NodePtr n = make(Kind::Unary);
                n->op = op;
                n->kids.push_back(unary());
                return n;
            }
        static constexpr std::array<std::pair<std::string_view, Kind>, 4> kWords = {
            std::pair{"load", Kind::Load}, {"defined", Kind::Defined}, {"keys", Kind::Keys}, {"values", Kind::Values}};
        for (const auto& [word, kind] : kWords)
            // `load ($path)` is the operator too (Line Statistics Plus): no function bears its name.
            if (isWord(word) && (kind == Kind::Load || !is("(", 1)) && (kind == Kind::Defined || !is(".", 1)) && !is(",", 1) && !is(")", 1) && !is(";", 1)) {
                NodePtr n = make(kind);
                ++at_;
                if (kind == Kind::Load && peek().type == Token::Type::String && is("::", 1)) {
                    n->text = next().text;
                    ++at_;
                }
                // `load "/a/" + $name + ".script"` loads the whole sum.
                n->kids.push_back(kind == Kind::Load ? binary(8) : unary());
                return n;
            }
        return postfix(false);
    }

    NodePtr postfix(bool eventTarget) {
        NodePtr e = primary();
        for (;;) {
            if (is(".") && (peek(1).type == Token::Type::Identifier || peek(1).type == Token::Type::Variable)) {
                ++at_;
                NodePtr m = make(Kind::Member);
                m->text = next().text;
                m->kids.push_back(std::move(e));
                e = std::move(m);
            } else if (is("[")) {
                ++at_;
                if (accept("]")) {
                    NodePtr a = make(Kind::AppendSlot);
                    a->kids.push_back(std::move(e));
                    e = std::move(a);
                    continue;
                }
                const int saved = std::exchange(ternary_, 0);
                NodePtr i = make(Kind::Index);
                i->kids.push_back(std::move(e));
                i->kids.push_back(expression());
                ternary_ = saved;
                expect("]");
                e = std::move(i);
            } else if (is("(") && !eventTarget) {
                ++at_;
                NodePtr c = make(Kind::Call);
                c->kids.push_back(std::move(e));
                const int saved = std::exchange(ternary_, 0);
                while (!accept(")")) {
                    c->kids.push_back(expression());
                    if (!is(")")) expect(",");
                }
                ternary_ = saved;
                e = std::move(c);
            } else if ((is("++") || is("--")) && !eventTarget) {
                NodePtr p = make(Kind::Postfix);
                p->op = next().text == "++" ? Op::Increment : Op::Decrement;
                p->kids.push_back(std::move(e));
                e = std::move(p);
            } else {
                return e;
            }
        }
    }

    NodePtr listItems(Kind kind) {
        NodePtr n = make(kind);
        expect("[");
        const int saved = std::exchange(ternary_, 0);
        while (!accept("]")) {
            n->kids.push_back(expression());
            if (!is("]")) expect(",");
        }
        ternary_ = saved;
        return n;
    }

    /// The body of a macro or a thread: a statement, or an expression.
    NodePtr body() {
        if (is("{") || isWord("loop") || isWord("while") || isWord("if") || isWord("foreach") || isWord("for") || isWord("with")) return statement();
        return assignment();
    }

    NodePtr primary() {
        const Token& t = peek();
        switch (t.type) {
        case Token::Type::End: fail("expected a value");
        case Token::Type::Int: {
            NodePtr n = make(Kind::Int);
            n->integer = next().integer;
            return n;
        }
        case Token::Type::Float: {
            NodePtr n = make(Kind::Float);
            n->real = next().real;
            return n;
        }
        case Token::Type::String: {
            NodePtr n = make(Kind::String);
            n->text = next().text;
            return n;
        }
        case Token::Type::Variable: {
            NodePtr n = make(Kind::Variable);
            n->text = next().text;
            return n;
        }
        case Token::Type::Punct:
            if (t.text == "(") return parenthesised();
            if (t.text == "[") return listItems(Kind::List);
            if (t.text == "." && (peek(1).type == Token::Type::Identifier || peek(1).type == Token::Type::Variable)) {
                ++at_;
                NodePtr n = make(Kind::ImplicitMember);
                n->text = next().text;
                return n;
            }
            fail("expected a value");
        case Token::Type::Identifier: break;
        }
        const std::string& w = t.text;
        if (w == "null" || w == "true" || w == "false" || w == "this" || w == "current" || w == "skip_frame") {
            NodePtr n = make(w == "null" ? Kind::Null : w == "true" ? Kind::True : w == "false" ? Kind::False : w == "this" ? Kind::This : w == "current" ? Kind::Current : Kind::SkipFrame);
            ++at_;
            return n;
        }
        if (w == "map" && is("[", 1)) {
            ++at_;
            return listItems(Kind::Map);
        }
        if (w == "macro" && (is("(", 1) || is("::", 1))) {
            NodePtr n = make(Kind::Macro);
            ++at_;
            if (accept("(")) {
                const int saved = std::exchange(ternary_, 0);
                while (!accept(")")) {
                    n->kids.push_back(expression());
                    if (!is(")")) expect(",");
                }
                ternary_ = saved;
            }
            expect("::");
            n->kids.push_back(body());
            return n;
        }
        if (w == "thread" && (is("::", 1) || peek(1).type == Token::Type::String)) {
            NodePtr n = make(Kind::Thread);
            ++at_;
            if (peek().type == Token::Type::String) n->text = next().text;
            expect("::");
            n->kids.push_back(body());
            return n;
        }
        NodePtr n = make(Kind::Identifier);
        n->text = next().text;
        return n;
    }

    std::vector<Token> tokens_;
    std::string path_;
    std::size_t at_ = 0;
    int ternary_ = 0; ///< inside the first branch of `?:`, where ':' ends it
};

} // namespace

namespace {

/// Some translations are UTF-16 (with its byte order mark): read as UTF-8.
std::string fromUtf16(std::string_view s) {
    const bool little = static_cast<unsigned char>(s[0]) == 0xFF;
    std::string out;
    const auto unit = [&](std::size_t i) -> char32_t {
        const auto a = static_cast<unsigned char>(s[i]), b = static_cast<unsigned char>(s[i + 1]);
        return little ? static_cast<char32_t>(a | b << 8) : static_cast<char32_t>(a << 8 | b);
    };
    for (std::size_t i = 2; i + 1 < s.size(); i += 2) {
        char32_t c = unit(i);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < s.size()) {
            const char32_t low = unit(i + 2);
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | c >> 6);
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | c >> 12);
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | c >> 18);
            out += static_cast<char>(0x80 | (c >> 12 & 0x3F));
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

} // namespace

Program parse(std::string_view source, std::string path) {
    std::string converted;
    if (source.size() >= 2 && ((source[0] == '\xFF' && source[1] == '\xFE') || (source[0] == '\xFE' && source[1] == '\xFF'))) {
        converted = fromUtf16(source);
        source = converted;
    }
    std::vector<Token> tokens = Lexer(source, path).run();
    return Parser(std::move(tokens), std::move(path)).run();
}

} // namespace ocim::script
