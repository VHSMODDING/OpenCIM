// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Scene.h"

#include "ui/Grid.h"
#include "formats/Bmp.h"

#include "script/Interpreter.h"
#include "script/Library.h"
#include "ui/UiEngine.h"

#include <cmath>
#include <algorithm>

namespace ocim::ui {

namespace {

using script::Interpreter;
using Args = std::vector<Value>;

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

class ColorMap : public script::Object {
public:
    explicit ColorMap(BmpImage image) : image_(std::move(image)) {}
    bool call(Interpreter&, const std::string& name, const Args& args, Value& result) override {
        if (name != "get") return false;
        std::uint32_t color = 0xffffffffu;
        if (!image_.rgba.empty()) {
            const auto x = static_cast<std::uint32_t>(std::clamp(arg(args, 0).toFloat(), 0.0, 1.0) * (image_.width - 1));
            const auto y = static_cast<std::uint32_t>(std::clamp(arg(args, 1).toFloat(), 0.0, 1.0) * (image_.height - 1));
            const auto* p = &image_.rgba[(static_cast<std::size_t>(y) * image_.width + x) * 4];
            color = 0xff000000u | std::uint32_t(p[0]) << 16 | std::uint32_t(p[1]) << 8 | p[2];
        }
        result = Value(static_cast<std::int64_t>(color));
        return true;
    }
private:
    BmpImage image_;
};

} // namespace

Vec3 vectorOf(const Value& v) {
    if (const auto o = std::dynamic_pointer_cast<Vector>(v.object())) return o->v;
    return {};
}

Value makeVector(Vec3 v) { return Value(std::static_pointer_cast<script::Object>(std::make_shared<Vector>(v))); }

std::string Vector::source() const {
    return "vector(" + script::toSource(Value(static_cast<double>(v.x))) + ", " +
        script::toSource(Value(static_cast<double>(v.y))) + ", " + script::toSource(Value(static_cast<double>(v.z))) + ")";
}

std::string Quat::source() const {
    return "quat(" + script::toSource(Value(static_cast<double>(x))) + ", " +
        script::toSource(Value(static_cast<double>(y))) + ", " + script::toSource(Value(static_cast<double>(z))) + ", " +
        script::toSource(Value(static_cast<double>(w))) + ")";
}

Value Vector::get(Interpreter& in, const std::string& name) {
    if (name == "x") return Value(static_cast<double>(v.x));
    if (name == "y") return Value(static_cast<double>(v.y));
    if (name == "z") return Value(static_cast<double>(v.z));
    if (name == "length") return Value(static_cast<double>(length(v)));
    return Object::get(in, name);
}

void Vector::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "x") v.x = static_cast<float>(value.toFloat());
    else if (name == "y") v.y = static_cast<float>(value.toFloat());
    else if (name == "z") v.z = static_cast<float>(value.toFloat());
    else Object::set(in, name, value);
}

bool Vector::operate(char op, const Value& other, bool left, Value& result) {
    if (op == 'n') {
        result = makeVector(v * -1.0f);
        return true;
    }
    if (const auto o = std::dynamic_pointer_cast<Vector>(other.object())) {
        const Vec3 a = left ? v : o->v, b = left ? o->v : v;
        if (op == '+') result = makeVector(a + b);
        else if (op == '-') result = makeVector(a - b);
        else if (op == '*') result = Value(static_cast<double>(dot(a, b)));
        else return false;
        return true;
    }
    if (!other.isNumber()) return false;
    const auto k = static_cast<float>(other.toFloat());
    if (op == '*') result = makeVector(v * k);
    else if (op == '/' && left) result = makeVector(v * (1.0f / k));
    else return false;
    return true;
}

Value Quat::get(Interpreter& in, const std::string& name) {
    if (name == "x") return Value(static_cast<double>(x));
    if (name == "y") return Value(static_cast<double>(y));
    if (name == "z") return Value(static_cast<double>(z));
    if (name == "w") return Value(static_cast<double>(w));
    return Object::get(in, name);
}

bool Quat::operate(char op, const Value& other, bool left, Value& result) {
    if (op != '*') return false;
    if (const auto o = std::dynamic_pointer_cast<Quat>(other.object())) {
        const Quat& a = left ? *this : *o;
        const Quat& b = left ? *o : *this;
        auto q = std::make_shared<Quat>();
        q->w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
        q->x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
        q->y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
        q->z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
        result = Value(std::static_pointer_cast<script::Object>(q));
        return true;
    }
    if (const auto o = std::dynamic_pointer_cast<Vector>(other.object()); o && left) {
        // v' = v + 2w (u x v) + 2 u x (u x v), u the vector part.
        const Vec3 u{x, y, z}, v = o->v;
        const Vec3 t = cross(u, v) * 2.0f;
        result = makeVector(v + t * w + cross(u, t));
        return true;
    }
    return false;
}

namespace {

/// A camera's currentPosition: where it is while it glides to its position.
/// OpenCiM's cameras are where they are told at once, so it is the position
/// (ui.script reads it and sets it to pan the view).
bool cameraPosition(const std::string& kind, const std::string& name) {
    return name == "currentPosition" && (kind == "floatingCamera" || kind == "flyingCamera");
}

} // namespace

void Stub::set(Interpreter& in, const std::string& name, const Value& value) {
    Module::set(in, cameraPosition(name_, name) ? "position" : name, value);
}

Value Stub::get(Interpreter& in, const std::string& name) {
    if (cameraPosition(name_, name)) {
        const auto it = props.find("position");
        return makeVector(it == props.end() ? Vec3{} : vectorOf(it->second));
    }
    if (const auto it = props.find(name); it != props.end()) return it->second;
    try {
        return Module::get(in, name);
    } catch (const script::ScriptError&) {
    }
    engine.stub(className() + "." + name);
    auto child = std::make_shared<Stub>(engine, name);
    child->visible = true;
    props[name] = Value(std::static_pointer_cast<script::Object>(child));
    return props[name];
}

bool Stub::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (Module::call(in, name, a, result)) return true;
    if (name == "setShaderParams" && a.size() >= 2) {
        // A material's custom parameters, kept for what draws it (the lines'
        // path: linepanel.script sets custom0 to quat(1, 0, 0, 0) on the selected line).
        props["shaderParams" + std::to_string(a[0].toInt())] = a[1];
        result = Value();
        return true;
    }
    engine.stub(className() + "." + name + "()");
    // Another stand-in, so that chains (`.getYardMaterial(0).flags |= ...`) go on.
    auto child = std::make_shared<Stub>(engine, name);
    child->visible = true;
    result = Value(std::static_pointer_cast<script::Object>(child));
    return true;
}

bool ParticleEmitter::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    result = Value();
    if (name == "setParticleScale") {
        growth_ = static_cast<float>(arg(a, 0).toFloat());
        growFrom_ = static_cast<float>(arg(a, 1).toFloat());
        growUntil_ = static_cast<float>(arg(a, 2).toFloat());
    } else if (name == "addColorRange") {
        colors_.push_back({static_cast<std::uint32_t>(arg(a, 0).toInt()), static_cast<std::uint32_t>(arg(a, 1).toInt())});
    } else if (name == "setTexture") {
        texture_ = arg(a, 0).toString();
        while (!texture_.empty() && texture_.front() == '/') texture_.erase(0, 1);
    } else {
        return Stub::call(in, name, a, result);
    }
    return true;
}

EmitterDef ParticleEmitter::def() const {
    EmitterDef d;
    const auto number = [&](const char* key, float& out) {
        if (const auto it = props.find(key); it != props.end()) out = static_cast<float>(it->second.toFloat());
    };
    const auto vector = [&](const char* key, Vec3& out) {
        if (const auto it = props.find(key); it != props.end()) out = vectorOf(it->second);
    };
    vector("position", d.position);
    vector("direction", d.direction);
    vector("gravitation", d.gravity);
    number("minParticleSpeed", d.minSpeed);
    number("maxParticleSpeed", d.maxSpeed);
    number("minParticleAngle", d.minAngle);
    number("maxParticleAngle", d.maxAngle);
    number("minParticleLife", d.minLife);
    number("maxParticleLife", d.maxLife);
    number("minParticleOrient", d.minOrient);
    number("maxParticleOrient", d.maxOrient);
    number("particleSize", d.size);
    number("particleAirResist", d.airResist);
    number("density", d.density);
    number("minOnTime", d.minOn);
    number("maxOnTime", d.maxOn);
    number("minOffTime", d.minOff);
    number("maxOffTime", d.maxOff);
    if (const auto it = props.find("particleBlend"); it != props.end()) {
        const auto blend = it->second.toInt();
        d.additive = blend == 2 || blend == 4; // BLEND_ADDITIVE, BLEND_ADDITIVE_ALPHA
    }
    if (const auto it = props.find("autoemit"); it != props.end()) d.autoemit = it->second.truthy();
    if (const auto it = props.find("conditions"); it != props.end()) d.conditions = static_cast<std::uint32_t>(it->second.toInt());
    d.visible = visible;
    d.growth = growth_;
    d.growFrom = growFrom_;
    d.growUntil = growUntil_;
    d.colors = colors_;
    d.texture = texture_;
    for (const auto& child : children)
        if (const auto e = std::dynamic_pointer_cast<ParticleEmitter>(child); e && !e->destroyed) d.carried.push_back(e->def());
    return d;
}

std::vector<EmitterDef> ParticleEmitter::of(const Module& owner) {
    std::vector<EmitterDef> out;
    for (const auto& child : owner.children)
        if (const auto e = std::dynamic_pointer_cast<ParticleEmitter>(child); e && !e->destroyed) out.push_back(e->def());
    return out;
}

bool Scene::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name != "tick") return Stub::call(in, name, a, result);
    // Lets what it holds live that many seconds at once (presimulate.script).
    for (const auto& child : children)
        if (const auto grid = std::dynamic_pointer_cast<Grid>(child)) grid->advance(arg(a, 0).toFloat());
    result = Value();
    return true;
}

Value SceneObject::get(Interpreter& in, const std::string& name) {
    if (name == "position") return makeVector(position);
    if (name == "orientation") return Value(std::static_pointer_cast<script::Object>(std::make_shared<Quat>(orientation)));
    if (name == "fov") return Value(static_cast<double>(fov));
    if (name == "minDistance") return Value(static_cast<double>(minDistance));
    if (name == "maxDistance") return Value(static_cast<double>(maxDistance));
    return Stub::get(in, name);
}

void SceneObject::set(Interpreter& in, const std::string& name, const Value& value) {
    if (name == "position") position = vectorOf(value);
    else if (name == "orientation") {
        if (const auto q = std::dynamic_pointer_cast<Quat>(value.object())) orientation = *q;
    } else if (name == "fov") fov = static_cast<float>(value.toFloat());
    else if (name == "minDistance") minDistance = static_cast<float>(value.toFloat());
    else if (name == "maxDistance") maxDistance = static_cast<float>(value.toFloat());
    else Stub::set(in, name, value);
}

bool SceneObject::call(Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "loadFromFile") {
        mesh = arg(a, 0).toString();
        if (mesh.starts_with('/')) mesh.erase(0, 1);
        result = Value(true);
        return true;
    }
    if (name == "colorize") {
        color = static_cast<std::uint32_t>(arg(a, 0).toInt());
        result = Value();
        return true;
    }
    return Stub::call(in, name, a, result);
}

void installScene(UiEngine& engine) {
    Interpreter& in = engine.interpreter();
    in.define("vector", [](Interpreter&, const Args& a) {
        return makeVector({static_cast<float>(arg(a, 0).toFloat()), static_cast<float>(arg(a, 1).toFloat()), static_cast<float>(arg(a, 2).toFloat())});
    });
    in.define("vector_x", [](Interpreter&, const Args& a) { return Value(static_cast<double>(vectorOf(arg(a, 0)).x)); });
    in.define("vector_y", [](Interpreter&, const Args& a) { return Value(static_cast<double>(vectorOf(arg(a, 0)).y)); });
    in.define("vector_z", [](Interpreter&, const Args& a) { return Value(static_cast<double>(vectorOf(arg(a, 0)).z)); });
    in.define("vector_length", [](Interpreter&, const Args& a) { return Value(static_cast<double>(length(vectorOf(arg(a, 0))))); });
    in.define("quat", [](Interpreter&, const Args& a) {
        auto q = std::make_shared<Quat>();
        if (a.size() == 2) {
            const Vec3 axis = vectorOf(a[1]);
            const float half = static_cast<float>(a[0].toFloat()) * 0.5f, s = std::sin(half);
            q->x = axis.x * s;
            q->y = axis.y * s;
            q->z = axis.z * s;
            q->w = std::cos(half);
        } else if (a.size() >= 4) {
            q->x = static_cast<float>(a[0].toFloat());
            q->y = static_cast<float>(a[1].toFloat());
            q->z = static_cast<float>(a[2].toFloat());
            q->w = static_cast<float>(a[3].toFloat());
        }
        return Value(std::static_pointer_cast<script::Object>(q));
    });
    in.constant("VEC_ZERO", makeVector({0, 0, 0}));
    in.constant("VEC_POS_X", makeVector({1, 0, 0}));
    in.constant("VEC_POS_Y", makeVector({0, 1, 0}));
    in.constant("VEC_POS_Z", makeVector({0, 0, 1}));
    in.constant("VEC_NEG_X", makeVector({-1, 0, 0}));
    in.constant("VEC_NEG_Y", makeVector({0, -1, 0}));
    in.constant("VEC_NEG_Z", makeVector({0, 0, -1}));
    in.constant("QUAT_IDENT", Value(std::static_pointer_cast<script::Object>(std::make_shared<Quat>())));

    // Scene parts: kept as stubs until the 3D side reads them.
    in.define("new_scene", [&engine](Interpreter&, const Args& a) {
        auto s = std::make_shared<Scene>(engine);
        s->attach(std::dynamic_pointer_cast<Module>(arg(a, 0).object()));
        return Value(std::static_pointer_cast<script::Object>(s));
    });
    for (const char* kind : {"new_object", "new_fixedCamera"}) {
        const std::string name = std::string(kind).substr(4);
        in.define(kind, [&engine, name](Interpreter&, const Args& a) {
            auto s = std::make_shared<SceneObject>(engine, name);
            s->attach(std::dynamic_pointer_cast<Module>(arg(a, 0).object()));
            return Value(std::static_pointer_cast<script::Object>(s));
        });
    }
    for (const char* kind : {"new_sky", "new_sun", "new_light", "new_moveableObject",
                             "new_floatingCamera", "new_flyingCamera", "new_particleEngine", "new_mover", "new_module", "new_boatContrain",
                             "new_achievements"}) {
        const std::string name = std::string(kind).substr(4);
        in.define(kind, [&engine, name](Interpreter&, const Args& a) {
            auto s = std::make_shared<Stub>(engine, name);
            s->attach(std::dynamic_pointer_cast<Module>(arg(a, 0).object()));
            engine.stub("new_" + name + "()");
            return Value(std::static_pointer_cast<script::Object>(s));
        });
    }
    for (const char* kind : {"new_particleEmitter", "new_emittingParticleEmitter"}) {
        const std::string name = std::string(kind).substr(4);
        in.define(kind, [&engine, name](Interpreter&, const Args& a) {
            auto s = std::make_shared<ParticleEmitter>(engine, name);
            s->attach(std::dynamic_pointer_cast<Module>(arg(a, 0).object()));
            return Value(std::static_pointer_cast<script::Object>(s));
        });
    }
    in.define("colormap", [&engine](Interpreter&, const Args& a) {
        BmpImage image;
        try { image = BmpImage::parse(engine.vfs().read(arg(a, 0).toString())); } catch (const std::exception&) {}
        return Value(std::static_pointer_cast<script::Object>(std::make_shared<ColorMap>(std::move(image))));
    });
    for (const char* fn : {"loadMaterial", "loadObject", "findCamera", "validatePackage", "toggle"}) {
        const std::string name = fn;
        in.define(fn, [&engine, name](Interpreter&, const Args&) {
            engine.stub(name + "()");
            auto s = std::make_shared<Stub>(engine, name);
            return Value(std::static_pointer_cast<script::Object>(s));
        });
    }
}

} // namespace ocim::ui
