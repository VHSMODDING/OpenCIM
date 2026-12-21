// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Controls.h"

#include "script/Interpreter.h"
#include "ui/Grid.h"
#include "ui/Scene.h"
#include "ui/UiEngine.h"

#include <algorithm>
#include <cmath>

namespace ocim::ui {

using script::ScriptError;
using Args = std::vector<Value>;

namespace {

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

std::uint32_t colour(const Value& v) { return static_cast<std::uint32_t>(v.toInt() & 0xFFFFFFFF); }

Value list(const std::vector<std::shared_ptr<Module>>& modules) {
    auto l = std::make_shared<script::List>();
    for (const auto& m : modules)
        if (!m->destroyed) l->items.emplace_back(std::static_pointer_cast<script::Object>(m));
    return Value(l);
}

/// Texture path and size from setImage's argument (a path or a texture).
bool imageOf(UiEngine& engine, const Value& v, std::string& path, int& w, int& h) {
    if (const auto o = v.object()) {
        if (const auto t = std::dynamic_pointer_cast<TextureRef>(o)) {
            path = t->path;
            w = t->width;
            h = t->height;
            return true;
        }
        return false;
    }
    path = v.isNull() ? std::string() : v.toString();
    while (!path.empty() && path.front() == '/') path.erase(0, 1);
    if (path.empty()) {
        w = h = 0;
        return true;
    }
    std::tie(w, h) = engine.textureSize(path);
    return true;
}

} // namespace

// Bag

Value Bag::get(script::Interpreter& in, const std::string& name) {
    if (const auto it = props.find(name); it != props.end()) return it->second;
    return Object::get(in, name);
}

void Bag::set(script::Interpreter&, const std::string& name, const Value& value) { props[name] = value; }

// Module

Value Module::get(script::Interpreter& in, const std::string& name) {
    if (name == "visible") return Value(visible);
    if (name == "enabled") return Value(enabled);
    if (name == "audible") return Value(audible);
    if (name == "tag") return tag;
    if (name == "destroyed") return Value(destroyed);
    if (name == "owner") {
        const auto p = parent();
        return p ? Value(std::static_pointer_cast<script::Object>(p)) : Value();
    }
    return Bag::get(in, name);
}

void Module::set(script::Interpreter& in, const std::string& name, const Value& value) {
    if (name == "visible") visible = value.truthy();
    else if (name == "enabled") enabled = value.truthy();
    else if (name == "audible") audible = value.truthy();
    else if (name == "tag") tag = value;
    else if (name == "owner") {
        // Moves it to another parent, on top of its children (loading.script
        // hands its picture to the desktop so).
        const auto p = std::dynamic_pointer_cast<Module>(value.object());
        if (p.get() != this) attach(p);
    } else Bag::set(in, name, value);
}

bool Module::call(script::Interpreter&, const std::string& name, const Args& a, Value& result) {
    result = Value();
    if (name == "show") visible = true;
    else if (name == "hide") visible = false;
    else if (name == "enable") enabled = true;
    else if (name == "disable") enabled = false;
    else if (name == "children") result = list(children);
    else if (name == "getChildCount") {
        std::int64_t n = 0;
        for (const auto& c : children) n += !c->destroyed;
        result = Value(n);
    } else if (name == "clear") {
        const auto copy = children;
        for (const auto& c : copy) {
            engine.interpreter().fire(c, "onDestroy");
            c->destroy();
        }
    } else if (name == "moveToFirst" || name == "sendToBack" || name == "moveToLast" || name == "bringToFront") {
        if (const auto p = parent()) {
            auto& list = p->children;
            const auto self = std::static_pointer_cast<Module>(shared_from_this());
            list.erase(std::remove(list.begin(), list.end(), self), list.end());
            if (name == "moveToFirst" || name == "sendToBack") list.insert(list.begin(), self);
            else list.push_back(self);
        }
    } else if (name == "init") {
    } else {
        (void)a;
        return false;
    }
    return true;
}

void Module::attach(const std::shared_ptr<Module>& parent) {
    detach();
    if (!parent) return;
    owner_ = parent;
    const auto self = std::static_pointer_cast<Module>(shared_from_this());
    parent->children.push_back(self);
    engine.interpreter().fire(parent, "onAddChild", Value(), {Value(std::static_pointer_cast<script::Object>(self))});
}

void Module::detach() {
    if (const auto p = parent()) {
        auto& list = p->children;
        list.erase(std::remove_if(list.begin(), list.end(), [this](const auto& c) { return c.get() == this; }), list.end());
        engine.interpreter().fire(p, "onRemoveChild", Value(), {Value(std::static_pointer_cast<script::Object>(shared_from_this()))});
    }
    owner_.reset();
}

void Module::destroy() {
    if (destroyed) return;
    const auto keep = shared_from_this();
    const auto copy = children;
    for (const auto& c : copy) {
        if (c->destroyed) continue;
        engine.interpreter().fire(c, "onDestroy");
        c->destroy();
    }
    children.clear();
    detach();
    destroyed = true;
    engine.forget(this);
}

// TextureRef

// TextureTarget

Value TextureTarget::get(script::Interpreter& in, const std::string& name) {
    if (name == "width") return Value(static_cast<std::int64_t>(texture->width));
    if (name == "height") return Value(static_cast<std::int64_t>(texture->height));
    return Stub::get(in, name);
}

bool TextureTarget::call(script::Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "getTexture") {
        result = Value(std::static_pointer_cast<script::Object>(texture));
        return true;
    }
    if (name == "resetTexture") {
        // A new picture to draw into; the last one stays as it was drawn
        // (objectlist/renderer.script: one picture per vehicle of the shop).
        static int serial = 0;
        auto t = std::make_shared<TextureRef>();
        t->path = "pixels:shot" + std::to_string(++serial);
        t->width = texture->width;
        t->height = texture->height;
        texture = t;
        result = Value(std::static_pointer_cast<script::Object>(t));
        return true;
    }
    return Stub::call(in, name, a, result);
}

Value TextureRef::get(script::Interpreter& in, const std::string& name) {
    if (name == "width") return Value(static_cast<std::int64_t>(width));
    if (name == "height") return Value(static_cast<std::int64_t>(height));
    if (name == "filename") return Value(path);
    return Object::get(in, name);
}

bool TextureRef::call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) {
    if (name != "saveToFile") return Object::call(in, name, args, result);
    result = Value(false);
    if (pixels.empty() || width <= 0 || height <= 0 || pixels.size() < std::size_t(width) * height || !writer || args.empty()) return true;
    std::string out;
    const auto u32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(v >> (8 * i) & 0xFF));
    };
    out += "DDS ";
    u32(124);
    u32(0x100F); // caps, height, width, pitch, pixel format
    u32(static_cast<std::uint32_t>(height));
    u32(static_cast<std::uint32_t>(width));
    u32(static_cast<std::uint32_t>(width) * 4);
    u32(0);
    u32(0);
    for (int i = 0; i < 11; ++i) u32(0);
    u32(32);
    u32(0x41); // RGB with alpha
    u32(0);
    u32(32);
    u32(0x00FF0000);
    u32(0x0000FF00);
    u32(0x000000FF);
    u32(0xFF000000);
    u32(0x1000);
    for (int i = 0; i < 4; ++i) u32(0);
    for (std::size_t i = 0; i < std::size_t(width) * height; ++i) { // RGBA in memory, BGRA in the file
        const std::uint32_t p = pixels[i];
        out.push_back(static_cast<char>(p >> 16 & 0xFF));
        out.push_back(static_cast<char>(p >> 8 & 0xFF));
        out.push_back(static_cast<char>(p & 0xFF));
        out.push_back(static_cast<char>(p >> 24 & 0xFF));
    }
    std::string outputPath = args[0].toString();
    while (!outputPath.empty() && outputPath.front() == '/') outputPath.erase(0, 1);
    result = Value(writer(outputPath, out));
    return true;
}

// Control

void Control::changed() {
    if (destroyed) return;
    engine.interpreter().fire(shared_from_this(), "onChangeRect");
}

void Control::setRect(double x, double y, double w, double h) {
    const bool same = x == left && y == top && w == width && h == height;
    left = x;
    top = y;
    width = w;
    height = h;
    if (!same) changed();
}

double Control::screenLeft() const {
    double x = left;
    for (auto p = parent(); p; p = p->parent())
        if (const auto c = std::dynamic_pointer_cast<Control>(p)) x += c->left;
    return x;
}

double Control::screenTop() const {
    double y = top;
    for (auto p = parent(); p; p = p->parent())
        if (const auto c = std::dynamic_pointer_cast<Control>(p)) y += c->top;
    return y;
}

float Control::opacity() const {
    float o = visibility;
    for (auto p = parent(); p; p = p->parent())
        if (const auto c = std::dynamic_pointer_cast<Control>(p)) o *= c->visibility;
    return std::clamp(o, 0.0f, 1.0f);
}

std::string Control::shownText(script::Interpreter& in) const {
    if (args.empty()) return text;
    std::vector<Value> values;
    for (const Value& a : args) values.push_back(a.callable() ? in.call(a) : a);
    return expandPattern(text, values);
}

TextLayout Control::layout(script::Interpreter& in) const {
    const float w = static_cast<float>(width) - marginLeft - marginRight;
    const float h = static_cast<float>(height) - marginTop - marginBottom;
    return layoutText(style, shownText(in), std::max(w, 0.0f), h, textAlign);
}

void Control::tick(double seconds) {
    if (blendTime_ <= 0) return;
    blendDone_ += static_cast<float>(seconds);
    const float t = std::min(blendDone_ / blendTime_, 1.0f);
    visibility = blendFrom_ + (blendTo_ - blendFrom_) * t;
    if (t >= 1) {
        blendTime_ = 0;
        if (blendTo_ <= 0) visible = false; // faded out: hidden
    }
}

Value Control::get(script::Interpreter& in, const std::string& name) {
    if (name == "left") return Value(left);
    if (name == "top") return Value(top);
    if (name == "width") return Value(width);
    if (name == "height") return Value(height);
    if (name == "desktopLeft") return Value(screenLeft());
    if (name == "desktopTop") return Value(screenTop());
    if (name == "clientWidth") return Value(width - marginLeft - marginRight);
    if (name == "clientHeight") return Value(height - marginTop - marginBottom);
    if (name == "mouseX") return Value(static_cast<double>(engine.mouseX()) - screenLeft());
    if (name == "mouseY") return Value(static_cast<double>(engine.mouseY()) - screenTop());
    if (name == "background") return Value(static_cast<std::int64_t>(background));
    if (name == "hotBackground") return Value(static_cast<std::int64_t>(hotBackground));
    if (name == "text") return Value(text);
    if (name == "textAlign") return Value(static_cast<std::int64_t>(textAlign));
    if (name == "visibility") return Value(static_cast<double>(visibility));
    if (name == "canActivate") return Value(canActivate);
    if (name == "clickThrough") return Value(clickThrough);
    if (name == "clickThroughSelf") return Value(clickThroughSelf);
    if (name == "active") return Value(engine.active().get() == this);
    if (name == "cropLeft") return Value(static_cast<double>(cropLeft));
    if (name == "cropTop") return Value(static_cast<double>(cropTop));
    if (name == "cropWidth") return Value(static_cast<double>(cropWidth));
    if (name == "cropHeight") return Value(static_cast<double>(cropHeight));
    if (name == "multiplier") return Value(multiplier);
    if (name == "maxTextLength") return Value(maxTextLength);
    if (name == "dragTarget") return dragTarget;
    if (name == "visibleLines") return Value(static_cast<std::int64_t>(layout(in).lines));
    return Module::get(in, name);
}

void Control::set(script::Interpreter& in, const std::string& name, const Value& v) {
    if (name == "left") {
        if (left != v.toFloat()) setRect(v.toFloat(), top, width, height);
    } else if (name == "top") {
        if (top != v.toFloat()) setRect(left, v.toFloat(), width, height);
    } else if (name == "width") {
        if (width != v.toFloat()) setRect(left, top, v.toFloat(), height);
    } else if (name == "height") {
        if (height != v.toFloat()) setRect(left, top, width, v.toFloat());
    } else if (name == "background") {
        background = colour(v);
    } else if (name == "hotBackground") {
        hotBackground = colour(v);
    } else if (name == "text") {
        text = v.toString();
        if (maxTextLength > 0 && static_cast<std::int64_t>(text.size()) > maxTextLength) text.resize(static_cast<std::size_t>(maxTextLength));
    } else if (name == "textAlign") {
        textAlign = static_cast<int>(v.toInt());
    } else if (name == "visibility") {
        visibility = static_cast<float>(v.toFloat());
        blendTime_ = 0;
    } else if (name == "canActivate") {
        canActivate = v.truthy();
    } else if (name == "clickThrough") {
        clickThrough = v.truthy();
    } else if (name == "clickThroughSelf") {
        clickThroughSelf = v.truthy();
    } else if (name == "active") {
        if (v.truthy()) engine.setActive(std::static_pointer_cast<Control>(shared_from_this()));
        else if (engine.active().get() == this) engine.setActive(nullptr);
    } else if (name == "multiplier") {
        multiplier = v.toFloat();
    } else if (name == "maxTextLength") {
        maxTextLength = v.toInt();
    } else if (name == "dragTarget") {
        dragTarget = v;
    } else {
        Module::set(in, name, v);
    }
}

bool Control::call(script::Interpreter& in, const std::string& name, const Args& a, Value& result) {
    result = Value();
    if (name == "setRect") {
        setRect(arg(a, 0).toFloat(), arg(a, 1).toFloat(), arg(a, 2).toFloat(), arg(a, 3).toFloat());
    } else if (name == "setPosition") {
        setRect(arg(a, 0).toFloat(), arg(a, 1).toFloat(), width, height);
    } else if (name == "setSize") {
        setRect(left, top, arg(a, 0).toFloat(), arg(a, 1).toFloat());
    } else if (name == "setImage") {
        // setImage(picture[, layer]): layer 1 is for the control's shader.
        if (arg(a, 1).toInt() > 0) {
            int w = 0, h = 0;
            imageOf(engine, arg(a, 0), image2, w, h);
        } else if (imageRef = std::dynamic_pointer_cast<TextureRef>(arg(a, 0).object()), !imageOf(engine, arg(a, 0), image, imageWidth, imageHeight)) {
            // A picture made by the 3D side (a render target): not drawn yet.
            engine.stub("Control.setImage(" + arg(a, 0).toString() + ")");
            image.clear();
        }
    } else if (name == "setShader") {
        shader = arg(a, 0).toString();
        while (!shader.empty() && shader.front() == '/') shader.erase(0, 1);
    } else if (name == "setCropRect") {
        cropLeft = static_cast<float>(arg(a, 0).toFloat());
        cropTop = static_cast<float>(arg(a, 1).toFloat());
        cropWidth = static_cast<float>(arg(a, 2).toFloat());
        cropHeight = static_cast<float>(arg(a, 3).toFloat());
    } else if (name == "setTiling") {
        tileX = static_cast<float>(arg(a, 0).toFloat());
        tileY = static_cast<float>(a.size() > 1 ? a[1].toFloat() : a[0].toFloat());
    } else if (name == "setBorder") {
        borderColor = colour(arg(a, 0));
        borderWidth = static_cast<float>(arg(a, 1).toFloat());
        borderSides = a.size() > 2 ? static_cast<int>(a[2].toInt()) : 15;
    } else if (name == "setFont") {
        std::string language = a.size() > 6 ? a[6].toString() : "";
        style.font = engine.font(arg(a, 0).toString(), language);
        style.color = colour(arg(a, 1));
        style.width = static_cast<float>(arg(a, 2).toFloat());
        style.height = static_cast<float>(a.size() > 3 ? a[3].toFloat() : style.width);
        style.spacing = static_cast<float>(arg(a, 4).toFloat());
        style.lineOffset = static_cast<float>(arg(a, 5).toFloat());
    } else if (name == "setTextShadow") {
        shadowColor = colour(arg(a, 0));
        shadowX = static_cast<float>(arg(a, 1).toFloat());
        shadowY = static_cast<float>(arg(a, 2).toFloat());
    } else if (name == "setMargins") {
        marginLeft = static_cast<float>(arg(a, 0).toFloat());
        marginTop = static_cast<float>(arg(a, 1).toFloat());
        marginRight = static_cast<float>(arg(a, 2).toFloat());
        marginBottom = static_cast<float>(arg(a, 3).toFloat());
    } else if (name == "blend") {
        const float to = static_cast<float>(arg(a, 0).toFloat());
        const float seconds = static_cast<float>(arg(a, 1).toFloat());
        // The scripts show and hide panels only with blend (briefing,
        // vehicle panels): fading in shows a hidden control from nothing,
        // fading out hides it at the end (assumed from how they use it).
        if (to > 0 && !visible) {
            visible = true;
            visibility = 0;
        }
        if (seconds <= 0) {
            visibility = to;
            blendTime_ = 0;
            if (to <= 0) visible = false;
        } else {
            blendFrom_ = visibility;
            blendTo_ = to;
            blendTime_ = seconds;
            blendDone_ = 0;
        }
    } else if (name == "setArg") {
        const auto i = static_cast<std::size_t>(std::max<std::int64_t>(0, arg(a, 0).toInt()));
        if (args.size() <= i) args.resize(i + 1);
        args[i] = arg(a, 1);
    } else if (name == "getTextWidth") {
        // The engine asks the control's font for the width of the text alone
        // (0x100a8050, no box width): the lines are not wrapped. The news
        // ticker relies on it: it sets a control 100 wide, then widens it to
        // the whole line this gives.
        result = Value(static_cast<double>(layoutText(style, shownText(in), 0, 0, textAlign).width));
    } else if (name == "getTextHeight") {
        // Wrapped in the control's width: the petition panel sizes its text
        // with it (*assumed*, 0x100a80a0 asks the font too).
        result = Value(static_cast<double>(layout(in).height));
    } else if (name == "getFormatIdAt") {
        // The format ({n:...}) of the character under a point of the control.
        const TextLayout l = layout(in);
        const float x = static_cast<float>(arg(a, 0).toFloat()) - marginLeft, y = static_cast<float>(arg(a, 1).toFloat()) - marginTop;
        std::int64_t id = -1;
        for (const PlacedGlyph& g : l.glyphs)
            if (x >= g.x && x < g.x + g.w && y >= g.y && y < g.y + g.h) id = g.format;
        result = Value(id);
    } else {
        return Module::call(in, name, a, result);
    }
    return true;
}

// Desktop

Value Desktop::get(script::Interpreter& in, const std::string& name) {
    if (name == "mouse") return mouse ? Value(std::static_pointer_cast<script::Object>(mouse)) : Value();
    return Control::get(in, name);
}

void Desktop::set(script::Interpreter& in, const std::string& name, const Value& value) {
    if (name == "mouse") mouse = std::dynamic_pointer_cast<Control>(value.object());
    else Control::set(in, name, value);
}

bool Desktop::call(script::Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if (name == "resetMouseDown") {
        engine.resetMouseDown();
        result = Value();
        return true;
    }
    return Control::call(in, name, a, result);
}

// Viewport

Value Viewport::get(script::Interpreter& in, const std::string& name) {
    if (name == "scene") return scene;
    if (name == "camera") return camera;
    return Control::get(in, name);
}

void Viewport::set(script::Interpreter& in, const std::string& name, const Value& value) {
    if (name == "scene") scene = value;
    else if (name == "camera") camera = value;
    else Control::set(in, name, value);
}

bool Viewport::call(script::Interpreter& in, const std::string& name, const Args& a, Value& result) {
    if ((name == "sendToBack" || name == "bringToFront" || name == "moveToFirst" || name == "moveToLast") && !parent()) {
        auto& list = engine.window()->video->viewports;
        const auto self = std::static_pointer_cast<Viewport>(shared_from_this());
        list.erase(std::remove(list.begin(), list.end(), self), list.end());
        if (name == "sendToBack" || name == "moveToFirst") list.insert(list.begin(), self);
        else list.push_back(self);
        result = Value();
        return true;
    }
    if (name == "addEffect" || name == "removeEffect") {
        if (const auto t = std::dynamic_pointer_cast<TextureTarget>(arg(a, 0).object())) {
            if (name == "addEffect") {
                t->texture->source = std::static_pointer_cast<Viewport>(shared_from_this());
                effect = t;
            } else {
                if (t->texture->source.lock() == shared_from_this()) t->texture->source.reset();
                if (effect.lock() == t) effect.reset();
            }
        }
        result = Value();
        return true;
    }
    if (name == "clearEffects" || name == "mirror" || name == "setViewportRect") {
        result = Value();
        return true;
    }
    return Control::call(in, name, a, result);
}

// EditControl

Value EditControl::get(script::Interpreter& in, const std::string& name) {
    if (name == "selStart") return Value(selStart);
    if (name == "selLength") return Value(selLength);
    if (name == "maxLength") return Value(maxLength);
    if (name == "caretColor") return Value(static_cast<std::int64_t>(caretColor));
    if (name == "rejectInput") return Value(rejectInput);
    if (name == "hideChar") return Value(hideChar);
    if (name == "blinkSpeed") return Value(blinkSpeed);
    return Control::get(in, name);
}

void EditControl::set(script::Interpreter& in, const std::string& name, const Value& v) {
    if (name == "selStart") selStart = std::clamp<std::int64_t>(v.toInt(), 0, static_cast<std::int64_t>(text.size()));
    else if (name == "selLength") selLength = v.toInt();
    else if (name == "maxLength") maxLength = v.toInt();
    else if (name == "caretColor") caretColor = colour(v);
    else if (name == "rejectInput") rejectInput = v.truthy();
    else if (name == "hideChar") hideChar = v.toString();
    else if (name == "blinkSpeed") blinkSpeed = v.toFloat();
    else {
        Control::set(in, name, v);
        if (name == "text") selStart = std::min<std::int64_t>(selStart, static_cast<std::int64_t>(text.size()));
    }
}

void EditControl::type(script::Interpreter& in, char32_t c) {
    if (c < 32) return;
    std::string bytes;
    appendUtf8(bytes, c);
    if (selLength > 0) {
        text.erase(static_cast<std::size_t>(selStart), static_cast<std::size_t>(selLength));
        selLength = 0;
    }
    if (maxLength > 0 && static_cast<std::int64_t>(text.size() + bytes.size()) > maxLength) return;
    rejectInput = false;
    const auto self = shared_from_this();
    in.fire(self, "onCheckInput", Value(), {Value(static_cast<std::int64_t>(c))});
    if (rejectInput || destroyed) return;
    selStart = std::clamp<std::int64_t>(selStart, 0, static_cast<std::int64_t>(text.size()));
    text.insert(static_cast<std::size_t>(selStart), bytes);
    selStart += static_cast<std::int64_t>(bytes.size());
    in.fire(self, "onChange");
}

bool EditControl::key(script::Interpreter& in, const std::string& name) {
    const auto size = static_cast<std::int64_t>(text.size());
    selStart = std::clamp<std::int64_t>(selStart, 0, size);
    // Steps over whole UTF-8 characters.
    const auto back = [&](std::int64_t at) {
        do --at;
        while (at > 0 && (static_cast<unsigned char>(text[static_cast<std::size_t>(at)]) & 0xC0) == 0x80);
        return std::max<std::int64_t>(at, 0);
    };
    const auto forward = [&](std::int64_t at) {
        do ++at;
        while (at < size && (static_cast<unsigned char>(text[static_cast<std::size_t>(at)]) & 0xC0) == 0x80);
        return std::min(at, size);
    };
    bool edited = false;
    if (name == "Backspace") {
        if (selLength > 0) {
            text.erase(static_cast<std::size_t>(selStart), static_cast<std::size_t>(selLength));
        } else if (selStart > 0) {
            const std::int64_t from = back(selStart);
            text.erase(static_cast<std::size_t>(from), static_cast<std::size_t>(selStart - from));
            selStart = from;
        }
        edited = true;
    } else if (name == "Delete") {
        if (selLength > 0) text.erase(static_cast<std::size_t>(selStart), static_cast<std::size_t>(selLength));
        else if (selStart < size) text.erase(static_cast<std::size_t>(selStart), static_cast<std::size_t>(forward(selStart) - selStart));
        edited = true;
    } else if (name == "Left") {
        if (selStart > 0) selStart = back(selStart);
    } else if (name == "Right") {
        if (selStart < size) selStart = forward(selStart);
    } else if (name == "Home") {
        selStart = 0;
    } else if (name == "End") {
        selStart = size;
    } else {
        return false;
    }
    selLength = 0;
    if (edited) in.fire(shared_from_this(), "onChange");
    return true;
}

// Video

bool Video::call(script::Interpreter&, const std::string& name, const Args& a, Value& result) {
    if (name == "renderViewport") {
        // Draws a viewport into its texture now: the vehicles of the shop.
        // The embedding does the drawing; a viewport of the city is drawn live instead.
        result = Value();
        if (const auto v = std::dynamic_pointer_cast<Viewport>(arg(a, 0).object())) {
            UiEngine::SceneShot shot;
            if (sceneShot(engine, *v, shot)) engine.addSceneShot(std::move(shot));
        }
        return true;
    }
    if (name == "getEffectTimer") {
        // The clock of the shaders' timer parameter, in seconds.
        result = Value(engine.seconds());
        return true;
    }
    if (name == "new_texture") {
        auto t = std::make_shared<TextureRef>();
        std::string path = a.empty() || a[0].isNull() ? std::string() : a[0].toString(); // none: drawn into later (renderMap)
        while (!path.empty() && path.front() == '/') path.erase(0, 1);
        t->path = path;
        std::tie(t->width, t->height) = engine.textureSize(path);
        result = Value(std::static_pointer_cast<script::Object>(t));
        return true;
    }
    if (name == "new_textureTarget") {
        // A picture the 3D side draws into: the viewport given it by addEffect.
        static int serial = 0;
        auto t = std::make_shared<TextureRef>();
        t->path = "target:" + std::to_string(++serial);
        t->width = static_cast<int>(arg(a, 0).toInt());
        t->height = static_cast<int>(arg(a, 1).toInt());
        t->target = true;
        auto holder = std::make_shared<TextureTarget>(engine, t);
        result = Value(std::static_pointer_cast<script::Object>(holder));
        return true;
    }
    if (name.starts_with("new_")) {
        // Effects and render targets of the 3D view.
        engine.stub("Video." + name + "()");
        result = Value(std::static_pointer_cast<script::Object>(std::make_shared<Stub>(engine, name.substr(4))));
        return true;
    }
    return false;
}

// Window

Window::Window(UiEngine& e) : Bag("Window"), engine(e), video(std::make_shared<Video>(e)) {}

Value Window::get(script::Interpreter& in, const std::string& name) {
    if (name == "video") return Value(std::static_pointer_cast<script::Object>(video));
    if (name == "fps" || name == "avgFps") return Value(60.0);
    if (name == "frameTime") return Value(1.0 / 60.0);
    // Once made (init), the window is the size it really got: the one the
    // settings asked for, or smaller when the screen cannot show it whole
    // (window.script lays out the viewport and the desktop with it).
    if (made && (name == "width" || name == "height")) return Value(static_cast<std::int64_t>(name == "width" ? engine.width() : engine.height()));
    if (name == "inputTarget") {
        for (auto it = inputTargets.rbegin(); it != inputTargets.rend(); ++it)
            if (const auto d = it->lock(); d && !d->destroyed) return Value(std::static_pointer_cast<script::Object>(d));
        return Value();
    }
    if (const auto it = props.find(name); it != props.end()) return it->second;
    if (name == "systemCursor" || name == "mouseCapture" || name == "fullscreen") return Value(false);
    return Bag::get(in, name);
}

void Window::set(script::Interpreter& in, const std::string& name, const Value& value) { Bag::set(in, name, value); }

bool Window::call(script::Interpreter&, const std::string& name, const Args& a, Value& result) {
    result = Value();
    if (name == "addInputTarget") {
        if (const auto d = std::dynamic_pointer_cast<Desktop>(arg(a, 0).object())) inputTargets.push_back(d);
    } else if (name == "removeInputTarget") {
        const auto d = arg(a, 0).object();
        // Removes one registration: the menus add and remove in pairs.
        for (auto it = inputTargets.rbegin(); it != inputTargets.rend(); ++it)
            if (it->lock() == d) {
                inputTargets.erase(std::next(it).base());
                break;
            }
    } else if (name == "init") {
        made = true;
    } else if (name == "update" || name == "captureScreen") {
    } else {
        return false;
    }
    return true;
}

} // namespace ocim::ui
