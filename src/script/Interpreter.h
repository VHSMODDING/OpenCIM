// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Code.h"
#include "script/Value.h"

#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace ocim::script {

struct ThreadState;
struct MachineDef;

/// A thread made by `thread :: ...`, as scripts see it: `delete` stops it.
class ThreadObject : public Object {
public:
    std::string className() const override { return "Thread"; }
    void destroy() override;
    std::weak_ptr<ThreadState> state;
};

/// An object made by `load`: the variables and functions of a script file.
class ScriptObject : public Object {
public:
    std::string className() const override { return "Script"; }
    Value get(Interpreter& in, const std::string& name) override;
    void set(Interpreter& in, const std::string& name, const Value& value) override;
    /// The file `exportVariables` writes to: the one it was loaded from,
    /// unless a script sets another.
    std::string scriptFilename;
};

/// Runs the game's scripts. The engine side (controls, sounds, the city)
/// comes as native functions and objects given by whoever owns it.
class Interpreter {
public:
    using Native = std::function<Value(Interpreter&, const std::vector<Value>&)>;

    Interpreter();
    ~Interpreter();

    /// Reads a file of the game, by its path from the root; none when missing.
    std::function<std::optional<std::string>(const std::string&)> reader;
    /// Writes (or with `append`, adds to) a file of the user's; false when it
    /// cannot. None: scripts cannot write.
    std::function<bool(const std::string& path, const std::string& text, bool append)> writer;
    /// Where `echo` and script errors go.
    std::function<void(const std::string&)> log;
    /// May change a `.states` file once read (by its path), before it runs.
    std::function<void(const std::string&, MachineDef&)> machineExtender;

    void define(const std::string& name, Native fn);
    /// Asked for a function no script and no define() has; may return none.
    std::function<Native(const std::string&)> resolver;
    void constant(const std::string& name, Value value);
    /// Variables shared by all scripts (`global $x`).
    std::unordered_map<std::string, Value> globals;

    /// Runs a script file with `self` as `this` (a new script object when
    /// none) and returns `this`. Threads it leaves join `group`. Functions
    /// the file lacks are looked for in `parent`.
    std::shared_ptr<Object> load(const std::string& path, std::shared_ptr<Object> self = nullptr, const std::string& group = "",
                                 const std::shared_ptr<Unit>& parent = nullptr);
    /// The same from source text, for tests and the console.
    std::shared_ptr<Object> run(const std::string& source, const std::string& path, std::shared_ptr<Object> self = nullptr);

    /// Runs code in the context of an object without making it the object's
    /// script: its functions and `$` variables are those of the object.
    /// `path` names the code in errors and keeps it compiled. Returns the
    /// value given by `return`.
    Value evaluate(const std::string& source, const std::string& path, const std::shared_ptr<Object>& self);

    /// Engine work for later: `fn` runs once `seconds` have passed, unless
    /// `owner` is gone by then.
    void after(double seconds, std::weak_ptr<Object> owner, std::function<void()> fn);

    /// Calls a function, macro or handler. If it waits, it goes on as a
    /// thread and this returns null.
    Value call(const Value& callable, const std::vector<Value>& args = {});
    /// Calls a function of the object's script by name, if it has one.
    std::optional<Value> callMethod(const std::shared_ptr<Object>& object, const std::string& name, const std::vector<Value>& args);
    /// A function of the object's script as a value, null when it has none.
    Value method(const std::shared_ptr<Object>& object, const std::string& name) const;
    /// Runs the handlers set for an event of the object. `filter` is the
    /// value between brackets (a key's name), null for events without one.
    /// Returns how many ran. Handlers set after `handlersBefore` (a value of
    /// handlerSerial()) are left out: an input event reaches only those set
    /// before it happened.
    int fire(const std::shared_ptr<Object>& object, const std::string& event, const Value& filter = Value(), const std::vector<Value>& args = {},
             std::uint64_t handlersBefore = UINT64_MAX);
    /// The number of event handlers set so far.
    std::uint64_t handlerSerial() const { return handlerSerial_; }

    /// Lets the threads go on: `skip_frame` returns `seconds`.
    void update(double seconds);
    double time() const { return time_; }
    /// `setRunSpeed(group, speed)`: the threads of the group wait and skip
    /// frames at that speed (0 stops their clock).
    void setRunSpeed(const std::string& group, double speed);
    /// The clock the threads of a group go by.
    double clock(const std::string& group) const;
    std::size_t threadCount() const;
    /// A file changed: the next load reads it again.
    void forgetFile(const std::string& path);
    /// Reports an error of the engine side, as script errors are.
    void fail(const std::string& what) { report(what); }
    /// Errors since the start, "file:line: what".
    const std::vector<std::string>& errors() const { return errors_; }

    /// Reads a member as `a.name` would (for engine code).
    Value member(const Value& object, const std::string& name);

private:
    /// The objects whose events are being handled, innermost last.
    std::vector<std::shared_ptr<Object>> firing_;
    friend class ThreadObject;
    Value execute(const std::shared_ptr<ThreadState>& thread);
    void step(ThreadState& t);
    bool recover(ThreadState& t, const std::string& what);
    void enter(ThreadState& t, const Callable& c, const std::vector<Value>& args);
    void invoke(ThreadState& t, const Value& callee, std::vector<Value> args, const std::shared_ptr<Object>& self);
    std::shared_ptr<Unit> compileFile(const std::string& path);
    Value start(const std::shared_ptr<Unit>& unit, const std::shared_ptr<Object>& self, const std::string& group);
    const FunctionCode* findFunction(const std::shared_ptr<Unit>& unit, const std::string& name, std::shared_ptr<Unit>* owner) const;
    std::string resolve(const std::string& path, const std::shared_ptr<Unit>& from) const;
    void report(const std::string& what);

    std::unordered_map<std::string, Native> natives_;
    std::uint64_t handlerSerial_ = 0;
    std::unordered_map<std::string, Value> constants_;
    std::unordered_map<std::string, std::shared_ptr<Unit>> units_;
    std::list<std::shared_ptr<ThreadState>> threads_;
    /// Named groups of threads run once resumed: `load "loading" :: file` is
    /// followed by `resume "loading"`, and the "game" threads a scenario
    /// starts in the menus wait for the game to begin.
    std::set<std::string> running_;
    std::vector<std::string> errors_;
    struct Timer {
        double at;
        std::weak_ptr<Object> owner;
        std::function<void()> fn;
    };
    std::vector<Timer> timers_;
    std::unordered_map<std::string, double> speeds_, clocks_;
    double time_ = 0, frame_ = 0;
    int depth_ = 0;
};

} // namespace ocim::script
