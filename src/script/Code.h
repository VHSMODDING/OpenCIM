// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Ast.h"
#include "script/Value.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ocim::script {

/// Instructions of the stack machine that runs scripts. A thread can stop
/// between any two of them (`wait`, `skip_frame`) and go on at the next frame.
enum class Opcode : std::uint8_t {
    Push,          ///< constants[a]
    Pop, Dup, Dup2,
    LoadLocal, StoreLocal,   ///< slot a
    LoadVar, StoreVar,       ///< names[a] on `this`, then the globals; StoreVar b=1: the globals
    LoadName,                ///< names[a]: a function, a constant or an engine global
    LoadThis, LoadCurrent, LoadImplicit,
    GetMember, SetMember,    ///< names[a]; '$' in front for variables
    GetIndex, SetIndex, Append,
    Call,                    ///< a arguments, the callee below them
    CallName,                ///< names[a], b arguments
    CallMember,              ///< names[a], b arguments, the object below them
    Unary, Binary,           ///< Node::Op a
    Jump, JumpIfFalse, JumpIfTrue, ///< to a; the conditional ones pop
    JumpIfArgs,              ///< to b when the call gave more than a arguments
    MakeReference,           ///< pops a setter, gives it to the `@` getter below
    /// `@$local`: the variable moves into a box that it and the reference share.
    RefLocal,                ///< slot a
    RefVar,                  ///< names[a], a variable of the function; else on to the general way, at the next instruction; done: to b
    JumpIfUndefined,         ///< pops and goes to a when the top is undefined
    MakeList, MakeMap,       ///< a items
    MakeClosure,             ///< functions[a]; b values on the stack for a macro
    MakeThread,              ///< functions[a], the group's name below
    RegisterEvent,           ///< functions[a], names[b]; the object and the filter on the stack
    IterBegin, IterNext, IterEnd, ///< foreach; IterNext jumps to a at the end; b=1: in reverse
    StoreCurrent,                 ///< `current = value` in a foreach: the item of the list or map changes
    WithBegin, WithEnd, PopImplicit,
    TryBegin, TryEnd,        ///< errors jump to a
    Return,
    SkipFrame, Wait,
    Load,                    ///< names[a] is the group, "" for none
    Defined, Keys, Values,
    Delete, Echo, Pause, Resume,
};

struct Instruction {
    Opcode op;
    std::int32_t a = 0, b = 0;
    std::int32_t line = 0;
};

struct FunctionCode {
    std::string name;
    std::vector<Instruction> code;
    std::vector<std::string> params;
    std::size_t inherited = 0;  ///< slots copied from the function where it was made
    std::size_t firstParam = 0; ///< slot of the first parameter (after the macro values)
    std::size_t locals = 0;
    /// Code of a function (or made inside one): a variable it sets that the
    /// script does not have is its own, as in the engine (`global` makes a
    /// script variable instead, `local` hides one of the script).
    bool function = false;
};

/// A compiled script file.
struct Unit {
    std::string path;
    std::vector<std::unique_ptr<FunctionCode>> functions; ///< [0] runs the file
    std::unordered_map<std::string, const FunctionCode*> named;
    std::vector<Value> constants;
    std::vector<std::string> names;
    std::weak_ptr<Unit> parent; ///< the script that loaded it, for functions it does not have
};

/// Compiles a parsed file. Throws ParseError on what cannot be compiled.
std::shared_ptr<Unit> compile(const Program& program);

} // namespace ocim::script
