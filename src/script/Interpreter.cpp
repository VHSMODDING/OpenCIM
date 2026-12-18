// SPDX-License-Identifier: GPL-3.0-or-later
#include "script/Interpreter.h"

#include "script/Library.h"
#include "script/Parser.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>

namespace ocim::script {

using Op = Node::Op;

struct Frame {
    std::shared_ptr<Unit> unit;
    const FunctionCode* fn = nullptr;
    std::shared_ptr<Object> self;
    std::vector<Value> locals;
    /// Variables the function set that its script does not have.
    std::shared_ptr<std::unordered_map<std::string, Value>> named;
    std::size_t pc = 0;
    std::size_t base = 0; ///< stack size when it started
    std::size_t argc = 0;
    Value closureImplicit;
    std::vector<Value> implicit;
    struct Iter {
        std::vector<Value> items;
        Value container;        ///< what it goes through, for `current = value`
        std::vector<Value> at;  ///< index or key of each item there
        std::size_t next = 0;
        Value current;
    };
    std::vector<Iter> iters;
    struct Trap { std::size_t handler, stack, iters, implicit; };
    std::vector<Trap> traps;
};

struct ThreadState {
    std::vector<Frame> frames;
    std::vector<Value> stack;
    std::string group;
    double wakeAt = 0;
    bool frameWait = false; ///< stopped at skip_frame: push the frame's time when it goes on
    bool started = false;
    bool done = false;
    Value result;
    std::shared_ptr<ThreadObject> handle;
};

void ThreadObject::destroy() {
    destroyed = true;
    if (const auto s = state.lock()) s->done = true;
}

namespace {

bool isReference(const Value& v) {
    const auto c = v.callable();
    return c && c->name == "@";
}

/// A reference to a value of its own, which the variable it came from now holds too.
Value box(Value initial) {
    auto cell = std::make_shared<Value>(std::move(initial));
    auto setter = std::make_shared<Callable>();
    setter->name = "@set";
    setter->native = [cell](Interpreter&, const std::vector<Value>& a) {
        *cell = a.empty() ? Value() : a[0];
        return Value();
    };
    auto getter = std::make_shared<Callable>();
    getter->name = "@";
    getter->native = [cell](Interpreter&, const std::vector<Value>&) { return *cell; };
    getter->setter = setter;
    return Value(getter);
}

std::int64_t asInt(const Value& v) { return v.toInt(); }

bool isFloat(const Value& v) { return v.type() == Value::Type::Float; }

Value arithmetic(Op op, const Value& a0, const Value& b0) {
    const auto numeric = [op](const Value& v) {
        Value n;
        if (const auto o = v.object(); o && op != Op::Equal && op != Op::NotEqual && o->number(n)) return n;
        return v;
    };
    const Value a = numeric(a0), b = numeric(b0);
    if (op == Op::Add && (a.isString() || b.isString())) return Value(a.toString() + b.toString());
    if (op == Op::Add && a.list() && b.list()) {
        auto l = std::make_shared<List>(*a.list());
        l->items.insert(l->items.end(), b.list()->items.begin(), b.list()->items.end());
        return Value(l);
    }
    if (op == Op::Equal) return Value(a == b);
    if (op == Op::NotEqual) return Value(!(a == b));
    if (op == Op::Less || op == Op::LessEqual || op == Op::Greater || op == Op::GreaterEqual) {
        int c;
        if (a.isString() && b.isString()) c = a.string().compare(b.string());
        else {
            const double x = a.toFloat(), y = b.toFloat();
            c = x < y ? -1 : x > y ? 1 : 0;
        }
        switch (op) {
        case Op::Less: return Value(c < 0);
        case Op::LessEqual: return Value(c <= 0);
        case Op::Greater: return Value(c > 0);
        default: return Value(c >= 0);
        }
    }
    if (op == Op::Add || op == Op::Subtract || op == Op::Multiply || op == Op::Divide) {
        const char c = op == Op::Add ? '+' : op == Op::Subtract ? '-' : op == Op::Multiply ? '*' : '/';
        Value r;
        if (const auto o = a.object(); o && o->operate(c, b, true, r)) return r;
        if (const auto o = b.object(); o && o->operate(c, a, false, r)) return r;
    }
    if (!a.isNumber() && !a.isNull()) throw ScriptError("not a number: " + a.toString());
    if (!b.isNumber() && !b.isNull()) throw ScriptError("not a number: " + b.toString());
    const bool real = isFloat(a) || isFloat(b);
    switch (op) {
    case Op::Add: return real ? Value(a.toFloat() + b.toFloat()) : Value(asInt(a) + asInt(b));
    case Op::Subtract: return real ? Value(a.toFloat() - b.toFloat()) : Value(asInt(a) - asInt(b));
    case Op::Multiply: return real ? Value(a.toFloat() * b.toFloat()) : Value(asInt(a) * asInt(b));
    case Op::Divide:
        if (real) return Value(a.toFloat() / b.toFloat());
        if (asInt(b) == 0) throw ScriptError("division by zero");
        return Value(asInt(a) / asInt(b));
    case Op::Modulo:
        if (real) return Value(std::fmod(a.toFloat(), b.toFloat()));
        if (asInt(b) == 0) throw ScriptError("division by zero");
        return Value(asInt(a) % asInt(b));
    case Op::ShiftLeft: return Value(asInt(a) << (asInt(b) & 63));
    case Op::ShiftRight: return Value(asInt(a) >> (asInt(b) & 63));
    case Op::BitAnd: return Value(asInt(a) & asInt(b));
    case Op::BitOr: return Value(asInt(a) | asInt(b));
    case Op::BitXor: return Value(asInt(a) ^ asInt(b));
    default: throw ScriptError("unknown operator");
    }
}

Value unaryOp(Op op, const Value& a) {
    switch (op) {
    case Op::Not: return Value(!a.truthy());
    case Op::Negate: {
        Value r;
        if (const auto o = a.object(); o && o->operate('n', Value(), true, r)) return r;
        return isFloat(a) ? Value(-a.toFloat()) : Value(-asInt(a));
    }
    case Op::Complement: return Value(~asInt(a));
    case Op::Length:
        if (const auto l = a.list()) return Value(static_cast<std::int64_t>(l->items.size()));
        if (const auto m = a.map()) return Value(static_cast<std::int64_t>(m->items.size()));
        if (a.isString()) return Value(static_cast<std::int64_t>(a.string().size()));
        if (a.isNull()) return Value(0);
        throw ScriptError("no length");
    default: throw ScriptError("unknown operator");
    }
}

} // namespace

Interpreter::Interpreter() = default;
Interpreter::~Interpreter() = default;

void Interpreter::define(const std::string& name, Native fn) { natives_[name] = std::move(fn); }

void Interpreter::constant(const std::string& name, Value value) { constants_[name] = std::move(value); }

void Interpreter::report(const std::string& what) {
    errors_.push_back(what);
    if (log) log("script error: " + what);
}

std::size_t Interpreter::threadCount() const {
    return static_cast<std::size_t>(std::count_if(threads_.begin(), threads_.end(), [](const auto& t) { return !t->done; }));
}

std::string Interpreter::resolve(const std::string& path, const std::shared_ptr<Unit>& from) const {
    if (!path.empty() && path[0] == '/') return path.substr(1);
    if (!from) return path;
    const std::size_t slash = from->path.rfind('/');
    return slash == std::string::npos ? path : from->path.substr(0, slash + 1) + path;
}

void Interpreter::forgetFile(const std::string& path) {
    std::string p = path;
    while (!p.empty() && p.front() == '/') p.erase(0, 1);
    units_.erase(p);
}

std::shared_ptr<Unit> Interpreter::compileFile(const std::string& path) {
    if (const auto it = units_.find(path); it != units_.end()) return it->second;
    const auto text = reader ? reader(path) : std::nullopt;
    if (!text) throw ScriptError("no such script: " + path);
    std::shared_ptr<Unit> unit;
    try {
        unit = compile(parse(*text, path));
    } catch (const ParseError& e) {
        throw ScriptError(e.what());
    }
    units_[path] = unit;
    return unit;
}

std::shared_ptr<Object> Interpreter::load(const std::string& path, std::shared_ptr<Object> self, const std::string& group,
                                          const std::shared_ptr<Unit>& parent) {
    const std::shared_ptr<Unit> unit = compileFile(resolve(path, nullptr));
    if (parent && unit->parent.expired()) unit->parent = parent;
    if (!self) self = std::make_shared<ScriptObject>();
    self->unit = unit;
    if (const auto so = std::dynamic_pointer_cast<ScriptObject>(self)) so->scriptFilename = unit->path;
    start(unit, self, group);
    return self;
}

Value Interpreter::start(const std::shared_ptr<Unit>& unit, const std::shared_ptr<Object>& self, const std::string& group) {
    auto t = std::make_shared<ThreadState>();
    t->group = group;
    Callable main;
    main.unit = unit;
    main.code = unit->functions.front().get();
    main.self = self;
    enter(*t, main, {});
    t->started = true;
    threads_.push_back(t);
    return execute(t);
}

Value Interpreter::evaluate(const std::string& source, const std::string& path, const std::shared_ptr<Object>& self) {
    std::shared_ptr<Unit> unit;
    if (const auto it = units_.find(path); it != units_.end()) {
        unit = it->second;
    } else {
        try {
            unit = compile(parse(source, path));
        } catch (const ParseError& e) {
            report(e.what());
            return Value();
        }
        units_[path] = unit;
    }
    if (self) unit->parent = self->unit;
    return start(unit, self, "");
}

void Interpreter::setRunSpeed(const std::string& group, double speed) {
    if (!speeds_.contains(group)) clocks_[group] = time_;
    speeds_[group] = speed;
}

double Interpreter::clock(const std::string& group) const {
    const auto it = clocks_.find(group);
    return it == clocks_.end() ? time_ : it->second;
}

void Interpreter::after(double seconds, std::weak_ptr<Object> owner, std::function<void()> fn) {
    timers_.push_back({time_ + seconds, std::move(owner), std::move(fn)});
}

std::shared_ptr<Object> Interpreter::run(const std::string& source, const std::string& path, std::shared_ptr<Object> self) {
    std::shared_ptr<Unit> unit;
    try {
        unit = compile(parse(source, path));
    } catch (const ParseError& e) {
        report(e.what());
        return nullptr;
    }
    units_[path] = unit;
    return load("/" + path, std::move(self));
}

void Interpreter::enter(ThreadState& t, const Callable& c, const std::vector<Value>& args) {
    Frame f;
    f.unit = c.unit;
    f.fn = c.code;
    f.self = c.self;
    f.base = t.stack.size();
    f.argc = args.size();
    f.locals.resize(std::max(c.code->locals, c.code->firstParam + c.code->params.size()));
    for (std::size_t i = 0; i < c.captured.size() && i < f.locals.size(); ++i) f.locals[i] = c.captured[i];
    if (c.capturedNamed) f.named = std::make_shared<std::unordered_map<std::string, Value>>(*c.capturedNamed);
    for (std::size_t i = 0; i < args.size() && i < c.code->params.size(); ++i) f.locals[c.code->firstParam + i] = args[i];
    f.closureImplicit = c.implicit;
    if (t.frames.size() > 200) throw ScriptError("calls too deep");
    t.frames.push_back(std::move(f));
}

const FunctionCode* Interpreter::findFunction(const std::shared_ptr<Unit>& unit, const std::string& name, std::shared_ptr<Unit>* owner) const {
    for (std::shared_ptr<Unit> u = unit; u; u = u->parent.lock())
        if (const auto it = u->named.find(name); it != u->named.end()) {
            if (owner) *owner = u;
            return it->second;
        }
    return nullptr;
}

Value Interpreter::call(const Value& callable, const std::vector<Value>& args) {
    auto t = std::make_shared<ThreadState>();
    t->started = true;
    try {
        invoke(*t, callable, args, nullptr);
    } catch (const ScriptError& e) {
        report(e.what());
        return Value();
    }
    if (t->frames.empty()) return t->stack.empty() ? Value() : t->stack.back();
    threads_.push_back(t);
    return execute(t);
}

Value Interpreter::method(const std::shared_ptr<Object>& object, const std::string& name) const {
    if (!object || !object->unit) return Value();
    std::shared_ptr<Unit> owner;
    const FunctionCode* f = findFunction(object->unit, name, &owner);
    if (!f) return Value();
    auto c = std::make_shared<Callable>();
    c->unit = owner;
    c->code = f;
    c->self = object;
    c->name = name;
    return Value(c);
}

std::optional<Value> Interpreter::callMethod(const std::shared_ptr<Object>& object, const std::string& name, const std::vector<Value>& args) {
    const Value f = method(object, name);
    if (f.isNull()) return std::nullopt;
    return call(f, args);
}

Value ScriptObject::get(Interpreter& in, const std::string& name) {
    if (name == "scriptFilename") return Value(scriptFilename);
    // A function of the script read as a member: the function, bound to it
    // (`MAIN.$toolbar.closeSubMenu` given to a button).
    if (const Value f = in.method(std::static_pointer_cast<Object>(shared_from_this()), name); !f.isNull()) return f;
    return Object::get(in, name);
}

void ScriptObject::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "scriptFilename") scriptFilename = value.toString();
    else Object::set(in, name, value);
}

int Interpreter::fire(const std::shared_ptr<Object>& object, const std::string& event, const Value& filter, const std::vector<Value>& args,
                      std::uint64_t handlersBefore) {
    if (!object || object->destroyed) return 0;
    // Copied: a handler may add or remove handlers.
    const std::vector<Object::Handler> handlers = object->handlers;
    int ran = 0;
    for (const Object::Handler& h : handlers) {
        if (h.name != event || h.serial > handlersBefore) continue;
        if (!h.filter.isNull() && !(h.filter == filter)) continue;
        if (h.body->self && h.body->self->destroyed && h.body->self != object) {
            if (std::getenv("OPENCIM_TRACE_STATES")) std::fprintf(stderr, "skip %s: script gone\n", event.c_str());
            continue; // set by a script since deleted
        }
        if (std::getenv("OPENCIM_TRACE_STATES") && event == "mouseDown") std::fprintf(stderr, "run %s\n", event.c_str());
        firing_.push_back(object);
        try {
            call(Value(h.body), args);
        } catch (...) {
            firing_.pop_back();
            throw;
        }
        firing_.pop_back();
        ++ran;
    }
    return ran;
}

void Interpreter::update(double seconds) {
    time_ += seconds;
    frame_ = seconds;
    for (const auto& [group, speed] : speeds_) clocks_[group] += seconds * speed;
    // A thread of a script that was deleted goes with it (assumed).
    for (const auto& t : threads_)
        if (!t->done && !t->frames.empty() && t->frames.front().self && t->frames.front().self->destroyed) t->done = true;
    // Timers that are due, in the order they fall; one may set new ones.
    for (;;) {
        auto due = timers_.end();
        for (auto it = timers_.begin(); it != timers_.end(); ++it)
            if (it->at <= time_ && (due == timers_.end() || it->at < due->at)) due = it;
        if (due == timers_.end()) break;
        Timer timer = std::move(*due);
        timers_.erase(due);
        const auto owner = timer.owner.lock();
        if (owner && !owner->destroyed) timer.fn();
    }
    std::vector<std::shared_ptr<ThreadState>> ready;
    for (const auto& t : threads_)
        if (!t->done && (t->group.empty() || running_.contains(t->group)) && (!t->started || t->frameWait || t->wakeAt <= clock(t->group))) ready.push_back(t);
    for (const auto& t : ready) {
        if (t->done) continue;
        if (!t->started) {
            t->started = true;
        } else if (t->frameWait) {
            t->frameWait = false;
            const auto speed = speeds_.find(t->group);
            t->stack.push_back(Value(speed == speeds_.end() ? seconds : seconds * speed->second));
        } else {
            t->wakeAt = 0;
        }
        execute(t);
    }
    threads_.remove_if([](const auto& t) { return t->done; });
}

Value Interpreter::member(const Value& value, const std::string& name) {
    if (const auto o = value.object()) {
        if (name[0] == '$') {
            const auto it = o->variables.find(name.substr(1));
            if (it == o->variables.end()) return Value::undefined();
            return it->second;
        }
        return o->get(*this, name);
    }
    if (const auto m = value.map(); m && name[0] == '$') {
        if (Value* v = m->find(Value(name.substr(1)))) return *v;
        return Value::undefined();
    }
    // An object deleted since still tells so: ui.script's dialogs check
    // `$dialog.destroyed` a moment after a click, when OK may have closed them.
    if (name == "destroyed" && value.type() == Value::Type::Object) return Value(true);
    throw ScriptError("cannot read " + name + " of " + value.toString());
}

void Interpreter::invoke(ThreadState& t, const Value& callee, std::vector<Value> args, const std::shared_ptr<Object>& self) {
    const auto c = callee.callable();
    if (!c) throw ScriptError("not a function: " + callee.toString());
    if (c->native) {
        t.stack.push_back(c->native(*this, args));
        return;
    }
    if (c->name == "@") args.clear();
    Callable target = *c;
    if (self && !target.self) target.self = self;
    enter(t, target, args);
}

Value Interpreter::execute(const std::shared_ptr<ThreadState>& thread) {
    ThreadState& t = *thread;
    ++depth_;
    while (!t.done && !t.frames.empty() && !t.frameWait && t.wakeAt <= clock(t.group)) {
        try {
            step(t);
        } catch (const ScriptError& e) {
            if (!recover(t, e.what())) break;
        }
    }
    --depth_;
    if (t.frames.empty() || t.done) {
        t.done = true;
        if (t.handle) t.handle->destroyed = true;
        return t.result;
    }
    return Value();
}

bool Interpreter::recover(ThreadState& t, const std::string& what) {
    const auto where = [](const Frame& f) {
        const std::size_t at = f.pc > 0 ? f.pc - 1 : 0;
        const int line = at < f.fn->code.size() ? f.fn->code[at].line : 0;
        return f.unit->path + ":" + std::to_string(line);
    };
    // Where it went wrong, before the frames without a handler unwind.
    const std::string inner = t.frames.empty() ? std::string() : where(t.frames.back());
    while (!t.frames.empty()) {
        Frame& f = t.frames.back();
        if (!f.traps.empty()) {
            const Frame::Trap trap = f.traps.back();
            f.traps.pop_back();
            t.stack.resize(trap.stack);
            f.iters.resize(trap.iters);
            f.implicit.resize(trap.implicit);
            f.pc = trap.handler;
            return true;
        }
        if (t.frames.size() == 1) break;
        t.stack.resize(f.base);
        t.frames.pop_back();
    }
    const std::string outer = where(t.frames.back());
    report(inner + ": " + what + (outer != inner ? " (from " + outer + ")" : ""));
    t.done = true;
    return false;
}

void Interpreter::step(ThreadState& t) {
    Frame& f = t.frames.back();
    if (f.pc >= f.fn->code.size()) throw ScriptError("ran past the end of " + f.fn->name);
    const Instruction& in = f.fn->code[f.pc++];
    auto& st = t.stack;
    const auto pop = [&] {
        Value v = std::move(st.back());
        st.pop_back();
        return v;
    };
    const auto names = [&](std::int32_t i) -> const std::string& { return f.unit->names[static_cast<std::size_t>(i)]; };
    const auto implicitObject = [&]() -> Value {
        if (!f.implicit.empty()) return f.implicit.back();
        if (!f.closureImplicit.isNull()) return f.closureImplicit;
        return f.self ? Value(f.self) : Value();
    };
    switch (in.op) {
    case Opcode::Push: st.push_back(f.unit->constants[static_cast<std::size_t>(in.a)]); return;
    case Opcode::Pop: st.pop_back(); return;
    case Opcode::Dup: st.push_back(st.back()); return;
    case Opcode::Dup2: {
        const Value a = st[st.size() - 2], b = st.back();
        st.push_back(a);
        st.push_back(b);
        return;
    }
    // A variable holding a reference (`@target`) reads and writes the target.
    case Opcode::LoadLocal: {
        const Value& v = f.locals[static_cast<std::size_t>(in.a)];
        st.push_back(isReference(v) ? call(v) : v);
        return;
    }
    case Opcode::StoreLocal: {
        Value& v = f.locals[static_cast<std::size_t>(in.a)];
        if (isReference(v) && v.callable()->setter) call(Value(v.callable()->setter), {st.back()});
        else v = st.back();
        return;
    }
    case Opcode::RefLocal: {
        Value& v = f.locals[static_cast<std::size_t>(in.a)];
        if (!isReference(v)) v = box(v);
        st.push_back(v);
        return;
    }
    case Opcode::RefVar: {
        // As StoreVar finds it: a variable of the function, maybe new. Those of the
        // object and the globals are read and written where they are: the general way.
        const std::string& n = names(in.a);
        Value* target = nullptr;
        if (f.named)
            if (const auto it = f.named->find(n); it != f.named->end()) target = &it->second;
        const bool known = target || (f.self && f.self->variables.contains(n)) || (!f.self && globals.contains(n));
        if (!target && !known) {
            if (!f.named) f.named = std::make_shared<std::unordered_map<std::string, Value>>();
            target = &((*f.named)[n] = Value::undefined());
        }
        if (!target) return;
        if (!isReference(*target)) *target = box(*target);
        st.push_back(*target);
        f.pc = static_cast<std::size_t>(in.b);
        return;
    }
    case Opcode::MakeReference: {
        const Value setter = pop();
        const auto getter = st.back().callable();
        getter->setter = setter.callable();
        return;
    }
    case Opcode::LoadVar: {
        const std::string& n = names(in.a);
        if (f.named && in.b == 0)
            if (const auto it = f.named->find(n); it != f.named->end()) {
                st.push_back(isReference(it->second) ? call(it->second) : it->second);
                return;
            }
        if (f.self)
            if (const auto it = f.self->variables.find(n); it != f.self->variables.end()) {
                st.push_back(isReference(it->second) ? call(it->second) : it->second);
                return;
            }
        if (const auto it = globals.find(n); it != globals.end()) {
            st.push_back(it->second);
            return;
        }
        st.push_back(Value::undefined());
        return;
    }
    case Opcode::StoreVar: {
        // `global $x = ...` in a function writes the script's variable, as
        // one without `global` outside functions does.
        const std::string& n = names(in.a);
        Value* target = nullptr;
        if (in.b == 0) {
            if (f.named)
                if (const auto it = f.named->find(n); it != f.named->end()) target = &it->second;
            const bool known = target || (f.self && f.self->variables.contains(n)) || (!f.self && globals.contains(n));
            if (!target && !known && f.fn->function) {
                if (!f.named) f.named = std::make_shared<std::unordered_map<std::string, Value>>();
                target = &(*f.named)[n];
            }
        }
        if (!target) target = !f.self ? &globals[n] : &f.self->variables[n];
        Value& v = *target;
        if (isReference(v) && v.callable()->setter) call(Value(v.callable()->setter), {st.back()});
        else v = st.back();
        return;
    }
    case Opcode::LoadName: {
        const std::string& n = names(in.a);
        std::shared_ptr<Unit> owner;
        if (const FunctionCode* fn = findFunction(f.unit, n, &owner)) {
            auto c = std::make_shared<Callable>();
            c->unit = owner;
            c->code = fn;
            c->self = f.self;
            c->name = n;
            st.push_back(Value(c));
            return;
        }
        if (const auto it = constants_.find(n); it != constants_.end()) {
            st.push_back(it->second);
            return;
        }
        if (const auto it = natives_.find(n); it != natives_.end()) {
            auto c = std::make_shared<Callable>();
            c->native = it->second;
            c->name = n;
            st.push_back(Value(c));
            return;
        }
        if (resolver)
            if (Native fn = resolver(n)) {
                natives_[n] = fn;
                auto c = std::make_shared<Callable>();
                c->native = std::move(fn);
                c->name = n;
                st.push_back(Value(c));
                return;
            }
        throw ScriptError("unknown name " + n);
    }
    case Opcode::LoadThis: st.push_back(f.self ? Value(f.self) : Value()); return;
    // `current`: the element of the nearest foreach, the object of the
    // nearest with, or the object an event handler was set on.
    case Opcode::LoadCurrent: st.push_back(implicitObject()); return;
    case Opcode::LoadImplicit: st.push_back(implicitObject()); return;
    case Opcode::GetMember: {
        const Value o = pop();
        st.push_back(member(o, names(in.a)));
        return;
    }
    case Opcode::SetMember: {
        const Value v = pop();
        const Value target = pop();
        const std::string& n = names(in.a);
        if (const auto o = target.object()) {
            if (n[0] == '$') o->variables[n.substr(1)] = v;
            else o->set(*this, n, v);
        } else if (const auto m = target.map(); m && n[0] == '$') {
            m->at(Value(n.substr(1))) = v;
        } else {
            throw ScriptError("cannot set " + n + " of " + target.toString());
        }
        st.push_back(v);
        return;
    }
    case Opcode::GetIndex: {
        const Value key = pop();
        const Value c = pop();
        if (const auto l = c.list()) {
            const std::int64_t i = key.toInt();
            if (i < 0 || i >= static_cast<std::int64_t>(l->items.size())) throw ScriptError("index out of range");
            st.push_back(l->items[static_cast<std::size_t>(i)]);
        } else if (const auto m = c.map()) {
            Value* v = m->find(key);
            st.push_back(v ? *v : Value::undefined());
        } else if (c.isString()) {
            const std::int64_t i = key.toInt();
            if (i < 0 || i >= static_cast<std::int64_t>(c.string().size())) throw ScriptError("index out of range");
            st.push_back(Value(static_cast<std::int64_t>(static_cast<unsigned char>(c.string()[static_cast<std::size_t>(i)]))));
        } else if (const auto o = c.object()) {
            const auto it = o->variables.find(key.toString());
            st.push_back(it == o->variables.end() ? Value::undefined() : it->second);
        } else {
            throw ScriptError("cannot index " + c.toString());
        }
        return;
    }
    case Opcode::SetIndex: {
        const Value v = pop();
        const Value key = pop();
        const Value c = pop();
        if (const auto l = c.list()) {
            const std::int64_t i = key.toInt();
            if (i < 0) throw ScriptError("index out of range");
            if (static_cast<std::size_t>(i) >= l->items.size()) l->items.resize(static_cast<std::size_t>(i) + 1);
            l->items[static_cast<std::size_t>(i)] = v;
        } else if (const auto m = c.map()) {
            m->at(key) = v;
        } else if (const auto o = c.object()) {
            o->variables[key.toString()] = v;
        } else {
            throw ScriptError("cannot index " + c.toString());
        }
        st.push_back(v);
        return;
    }
    case Opcode::Append: {
        const Value v = pop();
        const Value c = pop();
        if (const auto l = c.list()) l->items.push_back(v);
        else if (const auto m = c.map()) m->at(Value(static_cast<std::int64_t>(m->items.size()))) = v;
        else throw ScriptError("cannot append to " + c.toString());
        st.push_back(v);
        return;
    }
    case Opcode::Call: {
        std::vector<Value> args(st.end() - in.a, st.end());
        st.resize(st.size() - static_cast<std::size_t>(in.a));
        const Value callee = pop();
        invoke(t, callee, std::move(args), nullptr);
        return;
    }
    case Opcode::CallName: {
        std::vector<Value> args(st.end() - in.b, st.end());
        st.resize(st.size() - static_cast<std::size_t>(in.b));
        const std::string& n = names(in.a);
        std::shared_ptr<Unit> owner;
        if (const FunctionCode* fn = findFunction(f.unit, n, &owner)) {
            Callable c;
            c.unit = owner;
            c.code = fn;
            c.self = f.self;
            enter(t, c, args);
            return;
        }
        if (const auto it = natives_.find(n); it != natives_.end()) {
            st.push_back(it->second(*this, args));
            return;
        }
        if (resolver)
            if (Native fn = resolver(n)) {
                natives_[n] = fn;
                st.push_back(fn(*this, args));
                return;
            }
        throw ScriptError("unknown function " + n);
    }
    case Opcode::CallMember: {
        std::vector<Value> args(st.end() - in.b, st.end());
        st.resize(st.size() - static_cast<std::size_t>(in.b));
        const Value target = pop();
        const std::string& n = names(in.a);
        if (n[0] == '$') {
            invoke(t, member(target, n), std::move(args), nullptr);
            return;
        }
        const auto o = target.object();
        if (!o) throw ScriptError("cannot call " + n + " of " + target.toString());
        if (o->unit) {
            std::shared_ptr<Unit> owner;
            if (const FunctionCode* fn = findFunction(o->unit, n, &owner)) {
                Callable c;
                c.unit = owner;
                c.code = fn;
                c.self = o;
                enter(t, c, args);
                return;
            }
        }
        Value result;
        if (!o->call(*this, n, args, result) && !commonMethod(*this, o, n, args, result)) {
            // A script without the method: the object whose event is being
            // handled answers. ui.script pans the view with
            // `.getWorldPosition(x, y)` while handling MAIN.$player's keys and
            // mouse moves, and only the grid player has it (assumed rule).
            bool answered = false;
            if (std::dynamic_pointer_cast<ScriptObject>(o))
                for (auto it = firing_.rbegin(); it != firing_.rend() && !answered; ++it)
                    if (*it != o && !(*it)->destroyed) answered = (*it)->call(*this, n, args, result);
            if (!answered) throw ScriptError(o->className() + " has no method " + n);
        }
        st.push_back(result);
        return;
    }
    case Opcode::Unary: st.back() = unaryOp(static_cast<Op>(in.a), st.back()); return;
    case Opcode::Binary: {
        const Value b = pop();
        st.back() = arithmetic(static_cast<Op>(in.a), st.back(), b);
        return;
    }
    case Opcode::Jump: f.pc = static_cast<std::size_t>(in.a); return;
    case Opcode::JumpIfFalse:
        if (!pop().truthy()) f.pc = static_cast<std::size_t>(in.a);
        return;
    case Opcode::JumpIfTrue:
        if (pop().truthy()) f.pc = static_cast<std::size_t>(in.a);
        return;
    case Opcode::JumpIfArgs:
        if (f.argc > static_cast<std::size_t>(in.a)) f.pc = static_cast<std::size_t>(in.b);
        return;
    case Opcode::MakeList: {
        auto l = std::make_shared<List>();
        l->items.assign(st.end() - in.a, st.end());
        st.resize(st.size() - static_cast<std::size_t>(in.a));
        st.push_back(Value(l));
        return;
    }
    case Opcode::MakeMap: {
        auto m = std::make_shared<Map>();
        for (auto it = st.end() - in.a; it + 1 < st.end(); it += 2) m->at(*it) = *(it + 1);
        st.resize(st.size() - static_cast<std::size_t>(in.a));
        st.push_back(Value(m));
        return;
    }
    case Opcode::MakeClosure:
    case Opcode::RegisterEvent:
    case Opcode::MakeThread: {
        const FunctionCode* code = f.unit->functions[static_cast<std::size_t>(in.a)].get();
        auto c = std::make_shared<Callable>();
        c->unit = f.unit;
        c->code = code;
        c->self = f.self;
        c->implicit = implicitObject();
        c->captured.assign(f.locals.begin(), f.locals.begin() + static_cast<std::ptrdiff_t>(std::min(code->inherited, f.locals.size())));
        c->captured.resize(code->inherited);
        if (f.named) c->capturedNamed = std::make_shared<const std::unordered_map<std::string, Value>>(*f.named);
        c->name = code->name;
        if (in.op == Opcode::MakeClosure) {
            c->captured.insert(c->captured.end(), st.end() - in.b, st.end());
            st.resize(st.size() - static_cast<std::size_t>(in.b));
            st.push_back(Value(c));
        } else if (in.op == Opcode::RegisterEvent) {
            const Value filter = pop();
            const Value target = pop();
            const auto o = target.object();
            if (!o) throw ScriptError("event " + names(in.b) + " on " + target.toString());
            c->implicit = target;
            o->handlers.push_back({names(in.b), filter, c, ++handlerSerial_});
        } else {
            auto nt = std::make_shared<ThreadState>();
            nt->group = pop().toString();
            if (nt->group.empty()) nt->group = t.group;
            enter(*nt, *c, {});
            nt->handle = std::make_shared<ThreadObject>();
            nt->handle->state = nt;
            threads_.push_back(nt);
            st.push_back(Value(std::static_pointer_cast<Object>(nt->handle)));
        }
        return;
    }
    case Opcode::IterBegin: {
        const Value c = pop();
        Frame::Iter it;
        it.container = c;
        if (const auto l = c.list()) {
            it.items = l->items;
            for (std::size_t i = 0; i < l->items.size(); ++i) it.at.emplace_back(static_cast<std::int64_t>(i));
        } else if (const auto m = c.map()) {
            for (const auto& [k, v] : m->items) {
                it.items.push_back(v);
                it.at.push_back(k);
            }
        } else if (!c.isNull()) throw ScriptError("cannot go through " + c.toString());
        if (in.b) {
            std::reverse(it.items.begin(), it.items.end());
            std::reverse(it.at.begin(), it.at.end());
        }
        f.iters.push_back(std::move(it));
        f.implicit.push_back(Value());
        return;
    }
    case Opcode::IterNext: {
        Frame::Iter& it = f.iters.back();
        if (it.next >= it.items.size()) {
            f.pc = static_cast<std::size_t>(in.a);
            return;
        }
        it.current = it.items[it.next++];
        f.implicit.back() = it.current;
        return;
    }
    case Opcode::StoreCurrent: {
        if (f.iters.empty() || f.iters.back().next == 0) throw ScriptError("current is not an item here");
        Frame::Iter& it = f.iters.back();
        const Value v = st.back();
        const Value& key = it.at[it.next - 1];
        if (const auto l = it.container.list()) {
            const auto i = static_cast<std::size_t>(key.toInt());
            if (i < l->items.size()) l->items[i] = v;
        } else if (const auto m = it.container.map()) m->at(key) = v;
        it.current = v;
        f.implicit.back() = v;
        return;
    }
    case Opcode::IterEnd:
        f.iters.pop_back();
        f.implicit.pop_back();
        return;
    case Opcode::WithBegin: f.implicit.push_back(pop()); return;
    case Opcode::WithEnd:
    case Opcode::PopImplicit: f.implicit.pop_back(); return;
    case Opcode::TryBegin: f.traps.push_back({static_cast<std::size_t>(in.a), st.size(), f.iters.size(), f.implicit.size()}); return;
    case Opcode::TryEnd: f.traps.pop_back(); return;
    case Opcode::JumpIfUndefined:
        if (st.back().isUndefined()) {
            st.pop_back();
            f.pc = static_cast<std::size_t>(in.a);
        }
        return;
    case Opcode::Return: {
        Value v = pop();
        st.resize(f.base);
        t.frames.pop_back();
        if (t.frames.empty()) t.result = std::move(v);
        else st.push_back(std::move(v));
        return;
    }
    case Opcode::SkipFrame: t.frameWait = true; return;
    case Opcode::Wait: t.wakeAt = clock(t.group) + std::max(pop().toFloat(), 1e-9); return;
    case Opcode::Load: {
        const std::string path = resolve(pop().toString(), f.unit);
        if (!units_.contains(path) && !(reader && reader(path))) {
            // A missing file gives an empty script object, which can still
            // write the file (the user's settings and scores on a first run).
            auto empty = std::make_shared<ScriptObject>();
            empty->scriptFilename = path;
            st.push_back(Value(std::static_pointer_cast<Object>(empty)));
            return;
        }
        const std::shared_ptr<Unit> unit = compileFile(path);
        if (unit->parent.expired()) unit->parent = f.unit;
        auto self = std::make_shared<ScriptObject>();
        // Without a group of its own the script is in none, not in its loader's:
        // Line Statistics Plus, loaded by an add-on's game.script while the
        // "loading" group runs, waits with skip_frame for the desktop after
        // loading.script has paused that group, and goes on in the game.
        st.push_back(Value(std::static_pointer_cast<Object>(load("/" + path, self, names(in.a)))));
        return;
    }
    case Opcode::Keys:
    case Opcode::Values: {
        const Value c = pop();
        auto l = std::make_shared<List>();
        if (const auto m = c.map())
            for (const auto& [k, v] : m->items) l->items.push_back(in.op == Opcode::Keys ? k : v);
        else if (const auto list = c.list()) {
            if (in.op == Opcode::Values) l->items = list->items;
            else
                for (std::size_t i = 0; i < list->items.size(); ++i) l->items.push_back(Value(static_cast<std::int64_t>(i)));
        } else if (const auto o = c.object()) {
            for (const auto& [k, v] : o->variables) l->items.push_back(in.op == Opcode::Keys ? Value(k) : v);
        } else if (!c.isNull()) {
            throw ScriptError("no keys in " + c.toString());
        }
        st.push_back(Value(l));
        return;
    }
    case Opcode::Delete: {
        const Value v = pop();
        if (const auto o = v.object()) {
            fire(o, "onDestroy");
            o->destroy();
        }
        return;
    }
    case Opcode::Echo:
        if (log) log(pop().toString());
        else pop();
        return;
    case Opcode::Pause: running_.erase(pop().toString()); return;
    case Opcode::Resume: running_.insert(pop().toString()); return;
    case Opcode::Defined: return;
    }
}

} // namespace ocim::script
