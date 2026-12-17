// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ocim::script {

/// One node of a parsed script: an expression or a statement. The language is
/// the one of the game's .script files; docs/formats/scripts.md describes it.
struct Node {
    enum class Kind : std::uint8_t {
        // Expressions.
        Null, True, False, Int, Float, String,
        Variable,      ///< $name: a variable of the script, or of the object in `with`
        Identifier,    ///< a bare name: a function, a constant or an engine global
        This, Current, SkipFrame,
        Member,        ///< kids[0].name; `text` keeps the '$' of script members
        ImplicitMember,///< .name: of the object of `with`, of `foreach`, or of the script
        Index,         ///< kids[0][kids[1]]
        AppendSlot,    ///< kids[0][], only as the target of an assignment
        Call,          ///< kids[0](kids[1..])
        List, Map,     ///< [a, b], map [key, value, ...]
        Unary,         ///< op kids[0]: ! - ~ ++ -- # (length) @ (live reference)
        Postfix,       ///< kids[0] op: ++ --
        Binary, Assign,
        Ternary,       ///< kids[0] ? kids[1] : kids[2]
        Default,       ///< kids[0] : kids[1], the second if the first cannot be read
        Macro,         ///< macro(kids[0..n-1]) :: kids[n]; the values are taken when it is made, read as $0, $1...
        Thread,        ///< thread [kids[0]] :: body (the last kid); `text` empty when unnamed
        Load,          ///< load kids[0]; `text` the thread group of `load "group" :: file`, else empty
        Defined, Keys, Values,
        // Statements.
        Block, ExpressionStatement, If, While, DoWhile, For, Loop,
        Foreach,       ///< `text` is "reverse" for foreach_reverse
        With,
        Function,      ///< `text` name, params, kids: body then defaults (null when none)
        Event,         ///< kids[0] the object, `text` the event, kids[1] the filter or null, params, kids[2] the body
        Return, Break, Continue, Delete, Echo, Wait, WaitUntil,
        Global, Local, ///< the statement's variables are the global ones, or the function's own
        Pause, Resume, Empty,
    };
    enum class Op : std::uint8_t {
        None, Add, Subtract, Multiply, Divide, Modulo, ShiftLeft, ShiftRight, BitAnd, BitOr, BitXor,
        And, Or, Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,
        Not, Negate, Complement, Increment, Decrement, Length, Reference,
    };

    Kind kind = Kind::Empty;
    Op op = Op::None; ///< for Unary, Postfix, Binary and compound Assign
    int line = 0;
    std::string text;
    std::int64_t integer = 0;
    double real = 0;
    std::vector<std::string> params;
    std::vector<std::unique_ptr<Node>> kids;

    Node(Kind k, int l) : kind(k), line(l) {}
    Node* kid(std::size_t i) const { return i < kids.size() ? kids[i].get() : nullptr; }
};
using NodePtr = std::unique_ptr<Node>;

/// A parsed file: its statements in order.
struct Program {
    std::string path;
    std::vector<NodePtr> statements;
};

} // namespace ocim::script
