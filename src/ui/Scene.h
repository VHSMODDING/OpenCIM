// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "ui/Controls.h"

#include <map>
#include <string>

namespace ocim::ui {

/// vector(x, y, z): a value with x, y, z and the operators + - * /.
class Vector : public script::Object {
public:
    explicit Vector(Vec3 v = {}) : v(v) {}
    std::string className() const override { return "Vector"; }
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool operate(char op, const Value& other, bool left, Value& result) override;
    Vec3 v;
};

/// quat(angle, axis) or quat(x, y, z, w) (assumed order).
class Quat : public script::Object {
public:
    std::string className() const override { return "Quat"; }
    Value get(script::Interpreter& in, const std::string& name) override;
    /// quat * quat composes the rotations (the right one first), quat * vector
    /// turns the vector.
    bool operate(char op, const Value& other, bool left, Value& result) override;
    float x = 0, y = 0, z = 0, w = 1;
};

/// An engine object OpenCiM does not have yet (3D scene parts, effects):
/// it keeps what scripts set, gives sub-objects on demand and takes every
/// call, noting it in UiEngine::stubbed() so the missing parts are known.
class Stub : public Module {
public:
    Stub(UiEngine& engine, std::string name) : Module(engine, std::move(name)) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// In arithmetic a stand-in counts as 0 (flags |= ..., counts).
    bool number(Value& result) const override {
        result = Value(std::int64_t{0});
        return true;
    }
};

/// `new_scene()`: holds the grid and the parts of the 3D view.
class Scene : public Stub {
public:
    explicit Scene(UiEngine& engine) : Stub(engine, "scene") { visible = true; }
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
};

Vec3 vectorOf(const Value& v);
Value makeVector(Vec3 v);

/// vector, quat, vector_x..., the VEC_ and QUAT_ constants, and the scene
/// objects (new_scene, new_sun, new_object, cameras...).
void installScene(UiEngine& engine);

} // namespace ocim::ui
