// SPDX-License-Identifier: GPL-3.0-or-later
#include "script/Value.h"

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace ocim::script {

bool Value::truthy() const {
    switch (type()) {
    case Type::Null:
    case Type::Undefined: return false;
    case Type::Bool: return std::get<bool>(v_);
    case Type::Int: return std::get<std::int64_t>(v_) != 0;
    case Type::Float: return std::get<double>(v_) != 0;
    case Type::String: return !std::get<std::string>(v_).empty();
    case Type::Object: return object() != nullptr;
    // Empty lists and maps are false: the scripts loop `while (list)` and
    // test `if (keys map)` before taking the first item.
    case Type::List: return !list()->items.empty();
    case Type::Map: return !map()->items.empty();
    default: return true;
    }
}

std::int64_t Value::toInt() const {
    switch (type()) {
    case Type::Bool: return std::get<bool>(v_) ? 1 : 0;
    case Type::Int: return std::get<std::int64_t>(v_);
    case Type::Float: {
        const double d = std::get<double>(v_);
        return std::isfinite(d) && std::abs(d) < 9.2e18 ? static_cast<std::int64_t>(d) : 0;
    }
    case Type::String: return std::strtoll(std::get<std::string>(v_).c_str(), nullptr, 10);
    case Type::Null:
    case Type::Undefined: return 0;
    default: throw ScriptError("not a number");
    }
}

double Value::toFloat() const {
    switch (type()) {
    case Type::Bool: return std::get<bool>(v_) ? 1 : 0;
    case Type::Int: return static_cast<double>(std::get<std::int64_t>(v_));
    case Type::Float: return std::get<double>(v_);
    case Type::String: return std::strtod(std::get<std::string>(v_).c_str(), nullptr);
    case Type::Null:
    case Type::Undefined: return 0;
    default: throw ScriptError("not a number");
    }
}

std::string Value::toString() const {
    switch (type()) {
    case Type::Null:
    case Type::Undefined: return "null";
    case Type::Bool: return std::get<bool>(v_) ? "true" : "false";
    case Type::Int: return std::to_string(std::get<std::int64_t>(v_));
    case Type::Float: {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%g", std::get<double>(v_));
        return buf;
    }
    case Type::String: return std::get<std::string>(v_);
    case Type::List: return "[list]";
    case Type::Map: return "[map]";
    case Type::Object: {
        const auto o = object();
        return o ? "[" + o->className() + "]" : "null";
    }
    case Type::Callable: return "[function]";
    }
    return "";
}

std::string Value::key() const {
    // Each object is a key of its own, even among those of one class.
    if (type() == Type::Object) return "[object " + std::to_string(reinterpret_cast<std::uintptr_t>(std::get<std::shared_ptr<Object>>(v_).get())) + "]";
    return toString();
}

std::shared_ptr<Object> Value::object() const {
    if (type() != Type::Object) return nullptr;
    const auto& o = std::get<std::shared_ptr<Object>>(v_);
    return o && !o->destroyed ? o : nullptr;
}
std::shared_ptr<List> Value::list() const { return type() == Type::List ? std::get<std::shared_ptr<List>>(v_) : nullptr; }
std::shared_ptr<Map> Value::map() const { return type() == Type::Map ? std::get<std::shared_ptr<Map>>(v_) : nullptr; }
std::shared_ptr<Callable> Value::callable() const { return type() == Type::Callable ? std::get<std::shared_ptr<Callable>>(v_) : nullptr; }
const std::string& Value::string() const {
    static const std::string empty;
    return type() == Type::String ? std::get<std::string>(v_) : empty;
}

bool Value::operator==(const Value& o) const {
    const bool nullish = isNull() || (type() == Type::Object && !object());
    const bool otherNullish = o.isNull() || (o.type() == Type::Object && !o.object());
    if (nullish || otherNullish) return nullish && otherNullish;
    if (isNumber() && o.isNumber()) {
        if (type() == Type::Float || o.type() == Type::Float) return toFloat() == o.toFloat();
        return toInt() == o.toInt();
    }
    if (type() != o.type()) return false;
    switch (type()) {
    case Type::String: return string() == o.string();
    case Type::List: return list() == o.list();
    case Type::Map: return map() == o.map();
    case Type::Object: return object() == o.object();
    case Type::Callable: return callable() == o.callable();
    default: return false;
    }
}

Value* Map::find(const Value& key) {
    const auto it = index.find(key.key());
    return it == index.end() ? nullptr : &items[it->second].second;
}

Value& Map::at(const Value& key) {
    if (Value* v = find(key)) return *v;
    index[key.key()] = items.size();
    items.emplace_back(key, Value());
    return items.back().second;
}

bool Map::erase(const Value& key) {
    const auto it = index.find(key.key());
    if (it == index.end()) return false;
    items.erase(items.begin() + static_cast<std::ptrdiff_t>(it->second));
    index.clear();
    for (std::size_t i = 0; i < items.size(); ++i) index[items[i].first.key()] = i;
    return true;
}

Value Object::get(Interpreter&, const std::string& name) {
    if (name == "destroyed") return Value(destroyed); // every object of the engine has it
    throw ScriptError(className() + " has no property " + name);
}

void Object::set(Interpreter&, const std::string& name, const Value&) { throw ScriptError(className() + " has no property " + name); }

bool Object::call(Interpreter&, const std::string&, const std::vector<Value>&, Value&) { return false; }

} // namespace ocim::script
