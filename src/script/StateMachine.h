// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Value.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ocim::script {

class Interpreter;

/// A `.states` file: the states of the game's flow (logos, menus, loading,
/// play) and the actions that move between them. See docs/formats/scripts.md.
struct MachineDef {
    enum Flags : std::uint32_t {
        Junction = 1, ///< no name: goes on at once by the first transition whose condition holds
        Timed = 2,    ///< performs "timeout" after `seconds`
        Initial = 4,  ///< where the machine starts
        Final = 8,    ///< reaching it ends the machine (event onEnd)
    };
    struct State {
        std::string name;
        std::uint32_t flags = 0;
        float seconds = 0;
    };
    struct Transition {
        std::string action;    ///< empty: taken by a junction
        bool back = false;     ///< goes back to the state before this one
        std::uint32_t order = 0; ///< order in which a junction tries it
        int from = 0, to = 0;
        std::string condition; ///< script expression, empty: always
        std::string code;      ///< script statements run on the way
    };
    std::vector<State> states;
    std::vector<Transition> transitions;

    /// Throws std::runtime_error on a broken file.
    static MachineDef read(std::span<const std::uint8_t> bytes);
};

/// A running `.states` file. Its script (same name, `.script`) runs with the
/// machine as `this`; scripts call `perform("action")` and set handlers for
/// `enter::["State"]`, `exit::["State"]` and `onEnd`.
class StateMachine : public Object {
public:
    StateMachine(MachineDef def, std::string path);
    std::string className() const override { return "StateMachine"; }
    bool call(Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

    /// Enters the initial state.
    void begin(Interpreter& in);
    /// Takes the transition named `action` from the current state, if any.
    bool perform(Interpreter& in, const std::string& action);
    /// The current state's name, empty in a junction or before begin().
    std::string state() const;
    const MachineDef& def() const { return def_; }

private:
    void take(Interpreter& in, std::size_t transition);
    void arrive(Interpreter& in, int state);
    bool holds(Interpreter& in, std::size_t transition);

    MachineDef def_;
    std::string path_;
    int current_ = -1;
    /// The named states that led to the current one, oldest first, for back
    /// transitions. Coming again to a state of the list forgets those after
    /// it: Settings > Graphics > the restart message > Settings, then back,
    /// goes to what opened Settings, not to the message.
    std::vector<int> history_;
    unsigned visit_ = 0; ///< counts arrivals, so an old timeout does nothing
};

/// `loadStateMachine(path, parent)`: reads the `.states` file, runs the
/// script beside it with the machine as `this` (the parent's functions stay
/// reachable from it) and enters the initial state. Null when the file is
/// missing or broken (reported in the interpreter's errors).
std::shared_ptr<StateMachine> loadStateMachine(Interpreter& in, const std::string& path, const std::shared_ptr<Object>& parent);

} // namespace ocim::script
