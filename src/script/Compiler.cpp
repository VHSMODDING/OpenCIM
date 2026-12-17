// SPDX-License-Identifier: GPL-3.0-or-later
#include "script/Code.h"
#include "script/Parser.h"

#include <functional>

namespace ocim::script {
namespace {

using Kind = Node::Kind;
using Op = Node::Op;

class Compiler {
public:
    explicit Compiler(Unit& unit) : unit_(unit) {}

    void file(const Program& p) {
        FunctionCode* main = newFunction("<main>");
        hoist(p.statements);
        Scope scope{main, {}, 0};
        scope_ = &scope;
        for (const NodePtr& s : p.statements) statement(*s);
        emit(Opcode::Push, constant(Value()));
        emit(Opcode::Return);
        main->locals = scope.slots.size();
    }

private:
    struct Scope {
        FunctionCode* fn;
        std::unordered_map<std::string, std::int32_t> slots;
        std::size_t inherited;
    };
    struct Loop {
        std::vector<std::size_t> breaks, continues;
        int implicitDepth;
    };

    [[noreturn]] void fail(const Node& n, const std::string& what) const { throw ParseError(unit_.path, n.line, what); }

    FunctionCode* newFunction(std::string name) {
        unit_.functions.push_back(std::make_unique<FunctionCode>());
        unit_.functions.back()->name = std::move(name);
        return unit_.functions.back().get();
    }
    std::int32_t indexOf(const FunctionCode* f) const {
        for (std::size_t i = 0; i < unit_.functions.size(); ++i)
            if (unit_.functions[i].get() == f) return static_cast<std::int32_t>(i);
        return -1;
    }

    std::int32_t constant(Value v) {
        unit_.constants.push_back(std::move(v));
        return static_cast<std::int32_t>(unit_.constants.size() - 1);
    }
    std::int32_t name(const std::string& n) {
        const auto it = names_.find(n);
        if (it != names_.end()) return it->second;
        unit_.names.push_back(n);
        const auto i = static_cast<std::int32_t>(unit_.names.size() - 1);
        names_[n] = i;
        return i;
    }

    std::size_t emit(Opcode op, std::int32_t a = 0, std::int32_t b = 0) {
        scope_->fn->code.push_back({op, a, b, line_});
        return scope_->fn->code.size() - 1;
    }
    std::size_t here() const { return scope_->fn->code.size(); }
    void patch(std::size_t at, std::size_t target) { scope_->fn->code[at].a = static_cast<std::int32_t>(target); }

    /// Functions are known before the file runs, wherever they are written.
    void hoist(const std::vector<NodePtr>& statements) {
        for (const NodePtr& s : statements) {
            if (!s) continue;
            if (s->kind == Kind::Function) {
                Scope* saved = scope_;
                FunctionCode* f = newFunction(s->text);
                f->function = true;
                Scope scope{f, {}, 0};
                for (std::size_t i = 0; i < s->params.size(); ++i) scope.slots[s->params[i]] = static_cast<std::int32_t>(i);
                f->params = s->params;
                scope_ = &scope;
                const int savedLine = line_;
                line_ = s->line;
                // Defaults for the parameters not given.
                for (std::size_t i = 0; i < s->params.size(); ++i) {
                    const Node* d = s->kid(i + 1);
                    if (!d) continue;
                    const std::size_t skip = emit(Opcode::JumpIfArgs, static_cast<std::int32_t>(i), 0);
                    expression(*d);
                    emit(Opcode::StoreLocal, static_cast<std::int32_t>(i));
                    emit(Opcode::Pop);
                    scope_->fn->code[skip].b = static_cast<std::int32_t>(here());
                }
                std::vector<Loop> savedLoops = std::exchange(loops_, {});
                const int savedDepth = std::exchange(implicitDepth_, 0);
                hoist({}); // nothing: nested functions are found by the walk below
                statement(*s->kid(0));
                emit(Opcode::Push, constant(Value()));
                emit(Opcode::Return);
                f->locals = scope.slots.size();
                loops_ = std::move(savedLoops);
                implicitDepth_ = savedDepth;
                line_ = savedLine;
                scope_ = saved;
                unit_.named[s->text] = f;
            }
            for (const NodePtr& k : s->kids)
                if (k) hoistIn(*k);
        }
    }
    void hoistIn(const Node& n) {
        if (n.kind == Kind::Function) return; // done by hoist() at its level
        std::vector<NodePtr> nested;
        for (const NodePtr& k : n.kids)
            if (k && k->kind == Kind::Function) {
                // Compile it as if it were at the top: move a copy of the pointer through a list.
                hoistOne(*k);
            } else if (k) {
                hoistIn(*k);
            }
    }
    void hoistOne(const Node& f) {
        // Wrap in a temporary list without taking ownership.
        struct Holder { std::vector<NodePtr> list; } h;
        h.list.push_back(NodePtr(const_cast<Node*>(&f)));
        hoist(h.list);
        (void)h.list.back().release();
    }

    std::int32_t slot(const std::string& n) const {
        const auto it = scope_->slots.find(n);
        return it == scope_->slots.end() ? -1 : it->second;
    }
    std::int32_t declare(const std::string& n) {
        if (const std::int32_t s = slot(n); s >= 0) return s;
        const auto s = static_cast<std::int32_t>(scope_->slots.size());
        scope_->slots[n] = s;
        return s;
    }

    /// A function made where it is written: a thread, a handler, a macro or a
    /// live reference. It starts with the locals of the function around it.
    template <typename Body>
    std::int32_t closure(const std::string& label, const std::vector<std::string>& values, const std::vector<std::string>& params, Body body) {
        FunctionCode* f = newFunction(label);
        f->function = scope_->fn->function;
        Scope* saved = scope_;
        Scope scope{f, scope_->slots, scope_->slots.size()};
        f->inherited = scope.slots.size();
        for (const std::string& v : values) scope.slots[v] = static_cast<std::int32_t>(scope.slots.size());
        f->firstParam = scope.slots.size();
        for (const std::string& p : params) scope.slots[p] = static_cast<std::int32_t>(scope.slots.size());
        f->params = params;
        scope_ = &scope;
        std::vector<Loop> savedLoops = std::exchange(loops_, {});
        const int savedDepth = std::exchange(implicitDepth_, 0);
        body();
        f->locals = scope.slots.size();
        loops_ = std::move(savedLoops);
        implicitDepth_ = savedDepth;
        scope_ = saved;
        return indexOf(f);
    }

    void statement(const Node& n) {
        line_ = n.line;
        switch (n.kind) {
        case Kind::Block:
            for (const NodePtr& k : n.kids) statement(*k);
            return;
        case Kind::Empty:
        case Kind::Function: return;
        case Kind::ExpressionStatement:
            expression(*n.kid(0));
            emit(Opcode::Pop);
            return;
        case Kind::If: {
            expression(*n.kid(0));
            const std::size_t no = emit(Opcode::JumpIfFalse);
            statement(*n.kid(1));
            if (n.kid(2)) {
                const std::size_t end = emit(Opcode::Jump);
                patch(no, here());
                statement(*n.kid(2));
                patch(end, here());
            } else {
                patch(no, here());
            }
            return;
        }
        case Kind::While: {
            const std::size_t top = here();
            expression(*n.kid(0));
            const std::size_t out = emit(Opcode::JumpIfFalse);
            loopBody(*n.kid(1), top);
            emit(Opcode::Jump, static_cast<std::int32_t>(top));
            patch(out, here());
            closeLoop(here(), top);
            return;
        }
        case Kind::DoWhile: {
            const std::size_t top = here();
            loops_.push_back({{}, {}, implicitDepth_});
            statement(*n.kid(0));
            const std::size_t test = here();
            expression(*n.kid(1));
            emit(Opcode::JumpIfTrue, static_cast<std::int32_t>(top));
            closeLoop(here(), test);
            return;
        }
        case Kind::For: {
            if (n.kid(0)) {
                expression(*n.kid(0));
                emit(Opcode::Pop);
            }
            const std::size_t top = here();
            std::size_t out = 0;
            if (n.kid(1)) {
                expression(*n.kid(1));
                out = emit(Opcode::JumpIfFalse);
            }
            loops_.push_back({{}, {}, implicitDepth_});
            statement(*n.kid(3));
            const std::size_t step = here();
            if (n.kid(2)) {
                expression(*n.kid(2));
                emit(Opcode::Pop);
            }
            emit(Opcode::Jump, static_cast<std::int32_t>(top));
            if (n.kid(1)) patch(out, here());
            closeLoop(here(), step);
            return;
        }
        case Kind::Loop: {
            const std::size_t top = here();
            loopBody(*n.kid(0), top);
            emit(Opcode::Jump, static_cast<std::int32_t>(top));
            closeLoop(here(), top);
            return;
        }
        case Kind::Foreach: {
            expression(*n.kid(0));
            emit(Opcode::IterBegin, 0, n.text == "reverse" ? 1 : 0);
            ++implicitDepth_;
            const std::size_t top = emit(Opcode::IterNext);
            loops_.push_back({{}, {}, implicitDepth_});
            statement(*n.kid(1));
            emit(Opcode::Jump, static_cast<std::int32_t>(top));
            const std::size_t end = here();
            patch(top, end);
            closeLoop(end, top);
            --implicitDepth_;
            emit(Opcode::IterEnd);
            return;
        }
        case Kind::With:
            expression(*n.kid(0));
            emit(Opcode::WithBegin);
            ++implicitDepth_;
            statement(*n.kid(1));
            --implicitDepth_;
            emit(Opcode::WithEnd);
            return;
        case Kind::Event: {
            if (n.kid(0)) expression(*n.kid(0));
            else emit(Opcode::LoadImplicit);
            if (n.kid(1)) expression(*n.kid(1));
            else emit(Opcode::Push, constant(Value()));
            const Node& body = *n.kid(2);
            const std::int32_t f = closure("event " + n.text, {}, n.params, [&] {
                statement(body);
                emit(Opcode::Push, constant(Value()));
                emit(Opcode::Return);
            });
            emit(Opcode::RegisterEvent, f, name(n.text));
            return;
        }
        case Kind::Return:
            if (n.kid(0)) expression(*n.kid(0));
            else emit(Opcode::Push, constant(Value()));
            emit(Opcode::Return);
            return;
        case Kind::Break:
        case Kind::Continue: {
            if (loops_.empty()) fail(n, n.kind == Kind::Break ? "break outside a loop" : "continue outside a loop");
            Loop& l = loops_.back();
            for (int d = implicitDepth_; d > l.implicitDepth; --d) emit(Opcode::PopImplicit);
            (n.kind == Kind::Break ? l.breaks : l.continues).push_back(emit(Opcode::Jump));
            return;
        }
        case Kind::Delete:
            expression(*n.kid(0));
            emit(Opcode::Delete);
            return;
        case Kind::Echo:
        case Kind::Wait:
        case Kind::Pause:
        case Kind::Resume:
            expression(*n.kid(0));
            emit(n.kind == Kind::Echo ? Opcode::Echo : n.kind == Kind::Wait ? Opcode::Wait : n.kind == Kind::Pause ? Opcode::Pause : Opcode::Resume);
            return;
        case Kind::WaitUntil: {
            const std::size_t top = here();
            expression(*n.kid(0));
            const std::size_t done = emit(Opcode::JumpIfTrue);
            emit(Opcode::SkipFrame);
            emit(Opcode::Pop);
            emit(Opcode::Jump, static_cast<std::int32_t>(top));
            patch(done, here());
            return;
        }
        case Kind::Global: {
            const bool saved = std::exchange(global_, true);
            statement(*n.kid(0));
            global_ = saved;
            return;
        }
        case Kind::Local: {
            const Node& s = *n.kid(0);
            const Node* e = s.kind == Kind::ExpressionStatement ? s.kid(0) : &s;
            if (e && e->kind == Kind::Variable) {
                emit(Opcode::Push, constant(Value()));
                emit(Opcode::StoreLocal, declare(e->text));
                emit(Opcode::Pop);
                return;
            }
            if (e && e->kind == Kind::Assign && e->kid(0)->kind == Kind::Variable) declare(e->kid(0)->text);
            statement(s);
            return;
        }
        default:
            expression(n);
            emit(Opcode::Pop);
            return;
        }
    }

    void loopBody(const Node& body, std::size_t) {
        loops_.push_back({{}, {}, implicitDepth_});
        statement(body);
    }
    void closeLoop(std::size_t breakTarget, std::size_t continueTarget) {
        Loop l = std::move(loops_.back());
        loops_.pop_back();
        for (const std::size_t b : l.breaks) patch(b, breakTarget);
        for (const std::size_t c : l.continues) patch(c, continueTarget);
    }

    void loadVariable(const std::string& n) {
        if (const std::int32_t s = slot(n); s >= 0 && !global_) emit(Opcode::LoadLocal, s);
        else emit(Opcode::LoadVar, name(n.substr(1)), global_ ? 1 : 0);
    }
    void storeVariable(const std::string& n) {
        if (const std::int32_t s = slot(n); s >= 0 && !global_) emit(Opcode::StoreLocal, s);
        else emit(Opcode::StoreVar, name(n.substr(1)), global_ ? 1 : 0);
    }

    /// target = (value computed by `rhs`), leaving the value on the stack.
    void assign(const Node& target, const std::function<void()>& rhs, Op op, bool postfix = false) {
        const auto combine = [&] {
            rhs();
            if (op != Op::None) emit(Opcode::Binary, static_cast<std::int32_t>(op));
        };
        const auto undo = [&] {
            if (!postfix) return;
            emit(Opcode::Push, constant(Value(1)));
            emit(Opcode::Binary, static_cast<std::int32_t>(op == Op::Add ? Op::Subtract : Op::Add));
        };
        switch (target.kind) {
        case Kind::Variable:
            if (op != Op::None) loadVariable(target.text);
            combine();
            storeVariable(target.text);
            undo();
            return;
        case Kind::Member:
        case Kind::ImplicitMember:
            if (target.kind == Kind::Member) expression(*target.kid(0));
            else emit(Opcode::LoadImplicit);
            if (op != Op::None) {
                emit(Opcode::Dup);
                emit(Opcode::GetMember, name(target.text));
            }
            combine();
            emit(Opcode::SetMember, name(target.text));
            undo();
            return;
        case Kind::Index:
            expression(*target.kid(0));
            expression(*target.kid(1));
            if (op != Op::None) {
                emit(Opcode::Dup2);
                emit(Opcode::GetIndex);
            }
            combine();
            emit(Opcode::SetIndex);
            undo();
            return;
        case Kind::AppendSlot:
            if (op != Op::None) fail(target, "cannot update a new list item");
            expression(*target.kid(0));
            combine();
            emit(Opcode::Append);
            return;
        case Kind::Current:
            if (op != Op::None) emit(Opcode::LoadCurrent);
            combine();
            emit(Opcode::StoreCurrent);
            undo();
            return;
        default: fail(target, "cannot assign to this");
        }
    }

    void arguments(const Node& call, std::size_t first) {
        for (std::size_t i = first; i < call.kids.size(); ++i) expression(*call.kids[i]);
    }

    void expression(const Node& n) {
        line_ = n.line;
        switch (n.kind) {
        case Kind::Null: emit(Opcode::Push, constant(Value())); return;
        case Kind::True: emit(Opcode::Push, constant(Value(true))); return;
        case Kind::False: emit(Opcode::Push, constant(Value(false))); return;
        case Kind::Int: emit(Opcode::Push, constant(Value(n.integer))); return;
        case Kind::Float: emit(Opcode::Push, constant(Value(n.real))); return;
        case Kind::String: emit(Opcode::Push, constant(Value(n.text))); return;
        case Kind::Variable: loadVariable(n.text); return;
        case Kind::Identifier: emit(Opcode::LoadName, name(n.text)); return;
        case Kind::This: emit(Opcode::LoadThis); return;
        case Kind::Current: emit(Opcode::LoadCurrent); return;
        case Kind::SkipFrame: emit(Opcode::SkipFrame); return;
        case Kind::Member:
            expression(*n.kid(0));
            emit(Opcode::GetMember, name(n.text));
            return;
        case Kind::ImplicitMember:
            emit(Opcode::LoadImplicit);
            emit(Opcode::GetMember, name(n.text));
            return;
        case Kind::Index:
            expression(*n.kid(0));
            expression(*n.kid(1));
            emit(Opcode::GetIndex);
            return;
        case Kind::AppendSlot: fail(n, "a new list item can only be assigned");
        case Kind::Call: {
            const Node& callee = *n.kid(0);
            const auto argc = static_cast<std::int32_t>(n.kids.size() - 1);
            if (callee.kind == Kind::Identifier) {
                arguments(n, 1);
                emit(Opcode::CallName, name(callee.text), argc);
            } else if (callee.kind == Kind::Member || callee.kind == Kind::ImplicitMember) {
                if (callee.kind == Kind::Member) expression(*callee.kid(0));
                else emit(Opcode::LoadImplicit);
                arguments(n, 1);
                emit(Opcode::CallMember, name(callee.text), argc);
            } else {
                expression(callee);
                arguments(n, 1);
                emit(Opcode::Call, argc);
            }
            return;
        }
        case Kind::List:
        case Kind::Map:
            for (const NodePtr& k : n.kids) expression(*k);
            emit(n.kind == Kind::List ? Opcode::MakeList : Opcode::MakeMap, static_cast<std::int32_t>(n.kids.size()));
            return;
        case Kind::Unary:
            if (n.op == Op::Increment || n.op == Op::Decrement) {
                assign(*n.kid(0), [&] { emit(Opcode::Push, constant(Value(1))); }, n.op == Op::Increment ? Op::Add : Op::Subtract);
                return;
            }
            if (n.op == Op::Reference) {
                const Node& target = *n.kid(0);
                // A variable of the function: the caller sees what the callee writes, even
                // after a wait (mainmenu.script hands @$value to ui.script's dialog).
                std::size_t boxed = SIZE_MAX;
                if (target.kind == Kind::Variable && !global_) {
                    if (const std::int32_t s = slot(target.text); s >= 0) {
                        emit(Opcode::RefLocal, s);
                        return;
                    }
                    if (scope_->fn->function) boxed = emit(Opcode::RefVar, name(target.text.substr(1)));
                }
                const std::int32_t f = closure("@", {}, {}, [&] {
                    expression(target);
                    emit(Opcode::Return);
                });
                emit(Opcode::MakeClosure, f, 0);
                // Writing through it, when the target can take a value.
                if (target.kind == Kind::Variable || target.kind == Kind::Member || target.kind == Kind::ImplicitMember ||
                    target.kind == Kind::Index) {
                    const std::int32_t set = closure("@set", {}, {"@value"}, [&] {
                        const std::int32_t slot = scope_->slots.at("@value");
                        assign(target, [&] { emit(Opcode::LoadLocal, slot); }, Op::None);
                        emit(Opcode::Return);
                    });
                    emit(Opcode::MakeClosure, set, 0);
                    emit(Opcode::MakeReference);
                }
                if (boxed != SIZE_MAX) scope_->fn->code[boxed].b = static_cast<std::int32_t>(here());
                return;
            }
            expression(*n.kid(0));
            emit(Opcode::Unary, static_cast<std::int32_t>(n.op));
            return;
        case Kind::Postfix:
            assign(*n.kid(0), [&] { emit(Opcode::Push, constant(Value(1))); }, n.op == Op::Increment ? Op::Add : Op::Subtract, true);
            return;
        case Kind::Binary:
            if (n.op == Op::And || n.op == Op::Or) {
                expression(*n.kid(0));
                emit(Opcode::Dup);
                const std::size_t skip = emit(n.op == Op::And ? Opcode::JumpIfFalse : Opcode::JumpIfTrue);
                emit(Opcode::Pop);
                expression(*n.kid(1));
                patch(skip, here());
                return;
            }
            expression(*n.kid(0));
            expression(*n.kid(1));
            emit(Opcode::Binary, static_cast<std::int32_t>(n.op));
            return;
        case Kind::Assign: {
            const Node& value = *n.kid(1);
            assign(*n.kid(0), [&] { expression(value); }, n.op);
            return;
        }
        case Kind::Ternary: {
            expression(*n.kid(0));
            const std::size_t no = emit(Opcode::JumpIfFalse);
            expression(*n.kid(1));
            const std::size_t end = emit(Opcode::Jump);
            patch(no, here());
            expression(*n.kid(2));
            patch(end, here());
            return;
        }
        case Kind::Default:
        case Kind::Defined: {
            const std::size_t trap = emit(Opcode::TryBegin);
            expression(*n.kid(0));
            emit(Opcode::TryEnd);
            const std::size_t missing = emit(Opcode::JumpIfUndefined);
            if (n.kind == Kind::Defined) {
                emit(Opcode::Pop);
                emit(Opcode::Push, constant(Value(true)));
            }
            const std::size_t end = emit(Opcode::Jump);
            patch(trap, here());
            patch(missing, here());
            if (n.kind == Kind::Defined) emit(Opcode::Push, constant(Value(false)));
            else expression(*n.kid(1));
            patch(end, here());
            return;
        }
        case Kind::Macro: {
            const std::size_t count = n.kids.size() - 1;
            for (std::size_t i = 0; i < count; ++i) expression(*n.kids[i]);
            std::vector<std::string> values;
            for (std::size_t i = 0; i < count; ++i) values.push_back("$" + std::to_string(i));
            const Node& body = *n.kids.back();
            const std::int32_t f = closure("macro", values, {}, [&] { bodyOf(body); });
            emit(Opcode::MakeClosure, f, static_cast<std::int32_t>(count));
            return;
        }
        case Kind::Thread: {
            emit(Opcode::Push, constant(Value(n.text)));
            const Node& body = *n.kids.back();
            const std::int32_t f = closure("thread", {}, {}, [&] { bodyOf(body); });
            emit(Opcode::MakeThread, f);
            return;
        }
        case Kind::Load:
            expression(*n.kid(0));
            emit(Opcode::Load, name(n.text));
            return;
        case Kind::Keys:
        case Kind::Values:
            expression(*n.kid(0));
            emit(n.kind == Kind::Keys ? Opcode::Keys : Opcode::Values);
            return;
        default:
            // A statement where a value is expected: the body of a thread or macro.
            statement(n);
            emit(Opcode::Push, constant(Value()));
            return;
        }
    }

    /// The body of a macro or thread: its value is returned.
    void bodyOf(const Node& body) {
        const bool isStatement = body.kind >= Kind::Block;
        if (isStatement) {
            statement(body);
            emit(Opcode::Push, constant(Value()));
        } else {
            expression(body);
        }
        emit(Opcode::Return);
    }

    Unit& unit_;
    Scope* scope_ = nullptr;
    std::vector<Loop> loops_;
    int implicitDepth_ = 0;
    bool global_ = false;
    int line_ = 0;
    std::unordered_map<std::string, std::int32_t> names_;
};

} // namespace

std::shared_ptr<Unit> compile(const Program& program) {
    auto unit = std::make_shared<Unit>();
    unit->path = program.path;
    Compiler(*unit).file(program);
    return unit;
}

} // namespace ocim::script
