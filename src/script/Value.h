// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace ocim::script {

class Object;
struct List;
struct Map;
struct Callable;

/// Something went wrong while running a script: an unknown name, a wrong type.
/// `a : b` and `defined a` catch it.
struct ScriptError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// A value of the language. Lists, maps and objects are shared: copying the
/// value gives another name for the same list, as the engine's variants do.
class Value {
public:
    enum class Type : std::uint8_t { Null, Bool, Int, Float, String, List, Map, Object, Callable, Undefined };
    /// What reading a variable, a `$` member or a key that does not exist
    /// gives: like null, except for `defined` and `a : b`.
    struct UndefinedTag {};
    static Value undefined() {
        Value v;
        v.v_ = UndefinedTag{};
        return v;
    }

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : v_(b) {}
    Value(int i) : v_(static_cast<std::int64_t>(i)) {}
    Value(std::int64_t i) : v_(i) {}
    Value(double d) : v_(d) {}
    Value(float f) : v_(static_cast<double>(f)) {}
    Value(std::string s) : v_(std::move(s)) {}
    Value(const char* s) : v_(std::string(s)) {}
    Value(std::shared_ptr<List> l) : v_(std::move(l)) {}
    Value(std::shared_ptr<Map> m) : v_(std::move(m)) {}
    Value(std::shared_ptr<Object> o) : v_(std::move(o)) {}
    Value(std::shared_ptr<Callable> c) : v_(std::move(c)) {}

    Type type() const { return static_cast<Type>(v_.index()); }
    bool isNull() const { return type() == Type::Null || type() == Type::Undefined; }
    bool isUndefined() const { return type() == Type::Undefined; }
    bool isNumber() const { return type() == Type::Int || type() == Type::Float || type() == Type::Bool; }
    bool isString() const { return type() == Type::String; }

    bool truthy() const;
    std::int64_t toInt() const;
    double toFloat() const;
    std::string toString() const;
    /// The object, or null (also for an object already destroyed).
    std::shared_ptr<Object> object() const;
    std::shared_ptr<List> list() const;
    std::shared_ptr<Map> map() const;
    std::shared_ptr<Callable> callable() const;
    const std::string& string() const;

    bool operator==(const Value& o) const;
    /// Keys of maps: strings and numbers alike, as text.
    std::string key() const;

private:
    std::variant<std::monostate, bool, std::int64_t, double, std::string, std::shared_ptr<List>, std::shared_ptr<Map>, std::shared_ptr<Object>,
                 std::shared_ptr<Callable>, UndefinedTag>
        v_;
};

struct List {
    std::vector<Value> items;
};

/// Keeps the order in which keys were added: menus list them in that order.
struct Map {
    std::vector<std::pair<Value, Value>> items;
    std::unordered_map<std::string, std::size_t> index;
    Value* find(const Value& key);
    Value& at(const Value& key); ///< adds the key when missing
    bool erase(const Value& key);
};

class Interpreter;
struct Unit;

/// An object of the engine, or a script. Every object keeps the `$variables`
/// that scripts put on it; engine objects add properties, methods and events.
class Object : public std::enable_shared_from_this<Object> {
public:
    virtual ~Object() = default;
    virtual std::string className() const { return "Object"; }

    std::unordered_map<std::string, Value> variables; ///< without the '$'
    bool destroyed = false;
    /// The script file run with this object as `this`: its functions are the
    /// object's methods.
    std::shared_ptr<Unit> unit;

    /// Engine properties (`a.name`). Throw ScriptError for an unknown one.
    virtual Value get(Interpreter& in, const std::string& name);
    virtual void set(Interpreter& in, const std::string& name, const Value& value);
    /// Engine methods (`a.name(...)`). Returns false for an unknown one.
    virtual bool call(Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result);
    /// Operators on engine values (vectors): op is '+', '-', '*', '/' or 'n'
    /// (negation, `other` null). `left` tells whether this object is on the
    /// left. False when it has none for these operands.
    virtual bool operate(char op, const Value& other, bool left, Value& result) {
        (void)op, (void)other, (void)left, (void)result;
        return false;
    }
    /// The number an engine value stands for in arithmetic, if any.
    virtual bool number(Value& result) const {
        (void)result;
        return false;
    }
    /// Script representation for engine value objects retained in saves.
    virtual std::string source() const { return "null"; }
    /// `delete`: the engine object goes away.
    virtual void destroy() { destroyed = true; }

    /// Handlers set by `event object.name::[filter](...)`.
    struct Handler {
        std::string name;
        Value filter; ///< null: any
        std::shared_ptr<Callable> body;
        std::uint64_t serial = 0; ///< order in which handlers were set, over all objects
    };
    std::vector<Handler> handlers;
};

struct Unit;
struct FunctionCode;

/// What can be called: a function of a script, a macro with the values it
/// took, a handler or a thread body with the locals of where it was made, a
/// live reference (`@a`), or an engine function.
struct Callable {
    std::shared_ptr<Unit> unit;              ///< where its code is
    const FunctionCode* code = nullptr;
    std::shared_ptr<Object> self;            ///< its `this`
    std::vector<Value> captured;             ///< macro values ($0...), or the locals of the enclosing function
    std::shared_ptr<const std::unordered_map<std::string, Value>> capturedNamed; ///< the enclosing function's own variables
    Value implicit;                          ///< the object of `.name` where it was made
    std::function<Value(Interpreter&, const std::vector<Value>&)> native;
    std::string name;
    std::shared_ptr<Callable> setter;        ///< for `@target`: writes the target
};

} // namespace ocim::script
