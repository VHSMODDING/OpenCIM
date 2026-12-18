// SPDX-License-Identifier: GPL-3.0-or-later
#include "script/StateMachine.h"

#include <cstdio>
#include <cstdlib>

#include "script/Interpreter.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace ocim::script {

namespace {

// Every block starts with 8 bytes: a level byte (sub-blocks of a transition:
// 1 condition, 2 code), a depth byte (0 for the lists), a kind byte (1 state,
// 2 transition), the byte 5, then the size of what follows (u32).
struct Block {
    std::uint8_t level = 0, depth = 0, kind = 0;
    std::span<const std::uint8_t> body;
};

std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) {
    if (at + 4 > b.size()) throw std::runtime_error("states: truncated");
    return static_cast<std::uint32_t>(b[at]) | static_cast<std::uint32_t>(b[at + 1]) << 8 |
           static_cast<std::uint32_t>(b[at + 2]) << 16 | static_cast<std::uint32_t>(b[at + 3]) << 24;
}

std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t at) {
    if (at + 2 > b.size()) throw std::runtime_error("states: truncated");
    return static_cast<std::uint16_t>(b[at] | b[at + 1] << 8);
}

std::vector<Block> blocks(std::span<const std::uint8_t> b) {
    std::vector<Block> out;
    std::size_t at = 0;
    while (at + 8 <= b.size()) {
        if (b[at + 3] != 5) throw std::runtime_error("states: unknown block");
        const std::uint32_t size = u32(b, at + 4);
        if (at + 8 + size > b.size()) throw std::runtime_error("states: block past the end");
        out.push_back({b[at], b[at + 1], b[at + 2], b.subspan(at + 8, size)});
        at += 8 + size;
    }
    return out;
}

std::string text(std::span<const std::uint8_t> b, std::size_t size) {
    const std::size_t n = std::min(size, b.size());
    const auto* p = reinterpret_cast<const char*>(b.data());
    return std::string(p, strnlen(p, n));
}

void collect(std::span<const std::uint8_t> bytes, MachineDef& def) {
    for (const Block& k : blocks(bytes)) {
        if (k.depth == 0) {
            collect(k.body, def);
        } else if (k.kind == 1) {
            // Name (32 bytes), flags, seconds, then 4 bytes the editor used
            // for the drawing.
            MachineDef::State s;
            s.name = text(k.body, 32);
            s.flags = u32(k.body, 32);
            const std::uint32_t raw = u32(k.body, 36);
            std::memcpy(&s.seconds, &raw, 4);
            def.states.push_back(std::move(s));
        } else if (k.kind == 2) {
            // Action (32 bytes), kind (1: back), order, from, to (u16), 4
            // bytes for the drawing, then the condition and code blocks.
            MachineDef::Transition t;
            t.action = text(k.body, 32);
            t.back = u32(k.body, 32) == 1;
            t.order = u32(k.body, 36);
            t.from = u16(k.body, 40);
            t.to = u16(k.body, 42);
            if (k.body.size() > 48)
                for (const Block& sub : blocks(k.body.subspan(48))) {
                    if (sub.level == 1) t.condition = text(sub.body, sub.body.size());
                    else if (sub.level == 2) t.code = text(sub.body, sub.body.size());
                }
            def.transitions.push_back(std::move(t));
        }
    }
}

} // namespace

MachineDef MachineDef::read(std::span<const std::uint8_t> bytes) {
    MachineDef def;
    collect(bytes, def);
    const int n = static_cast<int>(def.states.size());
    for (const Transition& t : def.transitions)
        if (t.from < 0 || t.from >= n || t.to < 0 || t.to >= n) throw std::runtime_error("states: transition to no state");
    return def;
}

StateMachine::StateMachine(MachineDef def, std::string path) : def_(std::move(def)), path_(std::move(path)) {}

bool StateMachine::call(Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) {
    if (name == "perform") {
        result = Value(perform(in, args.empty() ? std::string() : args[0].toString()));
        return true;
    }
    return false;
}

std::string StateMachine::state() const {
    if (current_ < 0) return {};
    return def_.states[static_cast<std::size_t>(current_)].name;
}

void StateMachine::begin(Interpreter& in) {
    for (std::size_t i = 0; i < def_.states.size(); ++i)
        if (def_.states[i].flags & MachineDef::Initial) {
            arrive(in, static_cast<int>(i));
            return;
        }
}

bool StateMachine::perform(Interpreter& in, const std::string& action) {
    if (current_ < 0 || destroyed) return false;
    for (std::size_t i = 0; i < def_.transitions.size(); ++i) {
        const MachineDef::Transition& t = def_.transitions[i];
        if (t.from == current_ && t.action == action && holds(in, i)) {
            if (std::getenv("OPENCIM_TRACE_STATES")) std::fprintf(stderr, "%s: %s from %s\n", path_.c_str(), action.c_str(), def_.states[static_cast<std::size_t>(current_)].name.c_str());
            take(in, i);
            return true;
        }
    }
    if (std::getenv("OPENCIM_TRACE_STATES"))
        std::fprintf(stderr, "%s: no \"%s\" from %s\n", path_.c_str(), action.c_str(), current_ >= 0 ? def_.states[static_cast<std::size_t>(current_)].name.c_str() : "-");
    return false;
}

bool StateMachine::holds(Interpreter& in, std::size_t i) {
    const MachineDef::Transition& t = def_.transitions[i];
    if (t.condition.empty()) return true;
    const auto self = shared_from_this();
    return in.evaluate("return (" + t.condition + ");", path_ + "#" + std::to_string(i) + "?", self).truthy();
}

void StateMachine::take(Interpreter& in, std::size_t i) {
    const MachineDef::Transition t = def_.transitions[i];
    const auto self = shared_from_this();
    const MachineDef::State& from = def_.states[static_cast<std::size_t>(current_)];
    int to = t.to;
    if (t.back) {
        auto it = std::find(history_.rbegin(), history_.rend(), current_);
        if (it != history_.rend()) ++it;
        if (it == history_.rend()) return;
        to = *it;
    }
    if (!from.name.empty()) in.fire(self, "exit", Value(from.name));
    // The code runs between leaving and entering (assumed order).
    if (!t.code.empty()) in.evaluate(t.code, path_ + "#" + std::to_string(i), self);
    if (!destroyed) arrive(in, to);
}

void StateMachine::arrive(Interpreter& in, int state) {
    current_ = state;
    const unsigned visit = ++visit_;
    const MachineDef::State& s = def_.states[static_cast<std::size_t>(state)];
    const auto self = shared_from_this();
    if (!s.name.empty()) {
        if (const auto seen = std::find(history_.begin(), history_.end(), state); seen != history_.end()) history_.erase(seen + 1, history_.end());
        else history_.push_back(state);
        in.fire(self, "enter", Value(s.name));
    }
    if (destroyed || visit != visit_) return; // a handler moved on already
    if (s.flags & MachineDef::Final) {
        in.fire(self, "onEnd");
        return;
    }
    if (s.flags & MachineDef::Junction) {
        std::vector<std::size_t> ways;
        for (std::size_t i = 0; i < def_.transitions.size(); ++i)
            if (def_.transitions[i].from == state && def_.transitions[i].action.empty()) ways.push_back(i);
        std::stable_sort(ways.begin(), ways.end(), [&](std::size_t a, std::size_t b) { return def_.transitions[a].order < def_.transitions[b].order; });
        for (std::size_t i : ways)
            if (holds(in, i)) {
                take(in, i);
                return;
            }
        return;
    }
    if (s.flags & MachineDef::Timed) {
        std::weak_ptr<Object> weak = self;
        in.after(s.seconds, weak, [this, &in, visit] {
            if (visit == visit_) perform(in, "timeout");
        });
    }
}

std::shared_ptr<StateMachine> loadStateMachine(Interpreter& in, const std::string& path, const std::shared_ptr<Object>& parent) {
    const std::string file = path.starts_with('/') ? path.substr(1) : path;
    const auto bytes = in.reader ? in.reader(file) : std::nullopt;
    if (!bytes) {
        in.fail("no state machine " + path);
        return nullptr;
    }
    std::shared_ptr<StateMachine> machine;
    try {
        machine = std::make_shared<StateMachine>(
            MachineDef::read({reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size()}), file);
    } catch (const std::runtime_error& e) {
        in.fail(file + ": " + e.what());
        return nullptr;
    }
    if (in.machineExtender) {
        MachineDef def = machine->def();
        in.machineExtender(file, def);
        machine = std::make_shared<StateMachine>(std::move(def), file);
    }
    std::string script = file;
    if (const auto dot = script.rfind('.'); dot != std::string::npos) script.resize(dot);
    script += ".script";
    if (in.reader(script)) {
        machine->unit = nullptr;
        in.load("/" + script, machine, "", parent ? parent->unit : nullptr);
    }
    machine->begin(in);
    return machine;
}

} // namespace ocim::script
