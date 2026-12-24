// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "game/ParticleEffect.h"
#include "ui/Controls.h"

#include <map>
#include <string>

namespace ocim::ui {

/// vector(x, y, z): a value with x, y, z and the operators + - * /.
class Vector : public script::Object {
public:
    explicit Vector(Vec3 v = {}) : v(v) {}
    std::string className() const override { return "Vector"; }
    std::string source() const override;
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool operate(char op, const Value& other, bool left, Value& result) override;
    Vec3 v;
};

/// quat(angle, axis) or quat(x, y, z, w) (assumed order).
class Quat : public script::Object {
public:
    std::string className() const override { return "Quat"; }
    std::string source() const override;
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
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// In arithmetic a stand-in counts as 0 (flags |= ..., counts).
    bool number(Value& result) const override {
        result = Value(std::int64_t{0});
        return true;
    }
};

/// `new_particleEmitter(owner)` and `new_emittingParticleEmitter(owner)`: it
/// keeps what the script tells it (FUN_1005e550), for the effects drawn with
/// an object's instances (the fire's, metro/objects/misc/fire-medium.script).
/// An emitter made on another emitter is carried by that one's particles.
class ParticleEmitter : public Stub {
public:
    ParticleEmitter(UiEngine& engine, std::string name) : Stub(engine, std::move(name)) {}
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// What it emits, with the emitters its particles carry.
    EmitterDef def() const;
    /// The emitters of an object's script: the children of its type.
    static std::vector<EmitterDef> of(const Module& owner);

private:
    float growth_ = 0, growFrom_ = 0, growUntil_ = 1000;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> colors_;
    std::string texture_;
};

/// `$window.video.new_textureTarget(width, height, ...)`: a picture that the
/// viewport it is added to as an effect draws into. getTexture gives it.
class TextureTarget : public Stub {
public:
    TextureTarget(UiEngine& engine, std::shared_ptr<TextureRef> texture) : Stub(engine, "textureTarget"), texture(std::move(texture)) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::shared_ptr<TextureRef> texture;
};

/// `new_scene()`: holds the grid and the parts of the 3D view.
class Scene : public Stub {
public:
    explicit Scene(UiEngine& engine) : Stub(engine, "scene") { visible = true; }
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
};

/// `new_object(scene)` and `new_fixedCamera(scene)`: a model, or the camera,
/// of a small 3D scene of the interface (the trams of the main menu). Kept
/// as values for the renderer; other calls go to Stub.
class SceneObject : public Stub {
public:
    SceneObject(UiEngine& engine, std::string name) : Stub(engine, std::move(name)) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::string mesh;         ///< loadFromFile, without the leading slash
    Vec3 position;
    Quat orientation;
    std::uint32_t color = 0;  ///< colorize, ARGB; 0: none
    float fov = 60;           ///< cameras: degrees, top to bottom (assumed)
    float minDistance = 1, maxDistance = 1000;
};

Vec3 vectorOf(const Value& v);
Value makeVector(Vec3 v);

/// vector, quat, vector_x..., the VEC_ and QUAT_ constants, and the scene
/// objects (new_scene, new_sun, new_object, cameras...).
void installScene(UiEngine& engine);

} // namespace ocim::ui
