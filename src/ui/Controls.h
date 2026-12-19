// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Value.h"
#include "ui/Text.h"

#include <array>
#include <functional>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ocim::ui {

class UiEngine;
class Viewport;
using script::Value;

/// An engine object whose properties are settings: any property can be set
/// and reads back what was set (or its default). The window's video options
/// and the like.
class Bag : public script::Object {
public:
    explicit Bag(std::string name) : name_(std::move(name)) {}
    std::string className() const override { return name_; }
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    std::unordered_map<std::string, Value> props;

protected:
    std::string name_;
};

/// A node of the engine's display tree (GSystem's module): viewports,
/// desktops, controls, sounds. Children are drawn after their parent, the
/// last on top.
class Module : public Bag {
public:
    Module(UiEngine& engine, std::string name) : Bag(std::move(name)), engine(engine) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// Children go first, each told onDestroy; then it leaves its parent.
    void destroy() override;

    /// Makes it the last child of `parent` (on top) and tells the parent
    /// (onAddChild).
    void attach(const std::shared_ptr<Module>& parent);
    void detach();
    std::shared_ptr<Module> parent() const { return owner_.lock(); }

    UiEngine& engine;
    std::vector<std::shared_ptr<Module>> children;
    bool visible = false;
    bool enabled = true;
    bool audible = true;
    Value tag;

protected:
    std::weak_ptr<Module> owner_;
};

/// A texture as scripts hold it: `$window.video.new_texture(path)`.
class TextureRef : public script::Object {
public:
    std::string className() const override { return "Texture"; }
    Value get(script::Interpreter& in, const std::string& name) override;
    /// saveToFile(path): a picture made in memory as an uncompressed DDS (the
    /// small map saved next to a map of the editor, main.script's saveMapData).
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    /// Writes a file of the game's user folders; set by the engine.
    static inline std::function<bool(const std::string& path, const std::string& data)> writer;
    std::string path;
    int width = 0, height = 0;
    /// A render target (`new_textureTarget`): the viewport that draws into
    /// it, given by its addEffect. Its path starts with "target:".
    std::weak_ptr<Viewport> source;
    bool target = false;
    /// A picture made in memory (renderMap): RGBA bytes, width x height. Its
    /// path starts with "pixels:"; revision grows at each change.
    std::vector<std::uint32_t> pixels;
    unsigned revision = 0;
};

/// A rectangle of the interface: colour, picture, border, text, and the mouse
/// and key events of GSystem's controls.
class Control : public Module {
public:
    Control(UiEngine& engine, std::string name = "Control") : Module(engine, std::move(name)) {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

    void setRect(double x, double y, double w, double h);
    // For controls the engine itself gives a behaviour: the pointer came or
    // moved over it, left it, a button went down on it and up again; each frame, its place.
    virtual void pointerMoved() {}
    virtual void pointerLeft() {}
    virtual void pressed(int) {}
    virtual void released(int) {}
    virtual void follow() {}
    /// Lines the control draws over its picture, from its corner (the small
    /// map's frame of the view and routes of the lines).
    struct Stroke { float x0, y0, x1, y1; std::uint32_t color; float width; };
    virtual void strokes(std::vector<Stroke>&) const {}
    /// Position in the window.
    double screenLeft() const;
    double screenTop() const;
    /// The text as shown: the pattern with its arguments (setArg) put in.
    std::string shownText(script::Interpreter& in) const;
    TextLayout layout(script::Interpreter& in) const;
    /// Moves the blend on.
    void tick(double seconds);
    /// Draw opacity: its visibility times that of its parents.
    float opacity() const;

    double left = 0, top = 0, width = 0, height = 0;
    std::uint32_t background = 0;    ///< ARGB; with a picture, its tint
    std::uint32_t hotBackground = 0; ///< under the mouse, when not 0
    std::string image;               ///< texture path, empty: none
    /// The texture given to setImage, when it was one: a texture drawn into
    /// later (renderMap) changes what the control shows.
    std::shared_ptr<TextureRef> imageRef;
    /// Takes the current picture of imageRef.
    void syncImage() {
        if (imageRef && imageRef->path != image) {
            image = imageRef->path;
            imageWidth = imageRef->width;
            imageHeight = imageRef->height;
        }
    }
    std::string image2;              ///< second picture, for the shader
    std::string shader;              ///< the game's shader for this control, empty: plain
    int imageWidth = 0, imageHeight = 0;
    float cropLeft = 0, cropTop = 0, cropWidth = 1, cropHeight = 1;
    float tileX = 1, tileY = 1;
    std::uint32_t borderColor = 0;
    float borderWidth = 0;
    int borderSides = 15; ///< BORDER_* bits
    std::string text;
    int textAlign = AlignLeft | AlignTop;
    TextStyle style;
    std::uint32_t shadowColor = 0;
    float shadowX = 0, shadowY = 0;
    float marginLeft = 0, marginTop = 0, marginRight = 0, marginBottom = 0;
    float visibility = 1;
    bool canActivate = true;
    bool clickThrough = false;     ///< the mouse goes through it and its children
    bool clickThroughSelf = false; ///< through it, not its children
    std::vector<Value> args;       ///< setArg: values or functions for the text and gauges
    double multiplier = 1;
    std::int64_t maxTextLength = 0;
    Value dragTarget;

private:
    void changed();
    float blendFrom_ = 1, blendTo_ = 1, blendTime_ = 0, blendDone_ = 0;
};

/// A root of controls, the size of its viewport. `mouse` is the control that
/// follows the pointer.
class Desktop : public Control {
public:
    explicit Desktop(UiEngine& engine) : Control(engine, "Desktop") {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    std::shared_ptr<Control> mouse;
};

/// Where a scene is drawn (the city), under the controls it holds.
class Viewport : public Control {
public:
    explicit Viewport(UiEngine& engine) : Control(engine, "Viewport") {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    Value scene, camera;
    /// The picture it draws into (addEffect), if any.
    std::weak_ptr<class TextureTarget> effect;
};

/// A one-line text field: keys type into it.
class EditControl : public Control {
public:
    explicit EditControl(UiEngine& engine) : Control(engine, "EditControl") {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    /// A typed character; asks onCheckInput first.
    void type(script::Interpreter& in, char32_t c);
    /// Backspace, Delete, Left, Right, Home, End. False for other keys.
    bool key(script::Interpreter& in, const std::string& name);
    std::int64_t selStart = 0, selLength = 0, maxLength = 0;
    std::uint32_t caretColor = 0xFFFFFFFF;
    double blinkSpeed = 0.5;
    bool rejectInput = false;
    std::string hideChar;
};

/// new_graphControl: curves over time. Each update() adds one point to every
/// curve whose argument is set (setArg(curve, value)), the oldest leaves.
class GraphControl : public Control {
public:
    explicit GraphControl(UiEngine& engine) : Control(engine, "graphControl") {}
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;

    /// What to draw, from the control's corner.
    struct Line { float x0, y0, x1, y1; std::uint32_t color; };
    struct Label { float x, y; bool right; std::string text; }; ///< y: its middle; right: x is its right end
    struct Drawing { std::vector<Line> lines; std::vector<Label> labels; };
    Drawing drawing() const;

private:
    static constexpr std::size_t kCurves = 10;
    struct Curve {
        std::vector<float> values; ///< a ring of segments_ values, empty: not used
        std::uint32_t color = 0xFFFFFFFF;
    };
    std::array<Curve, kCurves> curves_;
    std::int64_t segments_ = 256, offset_ = 0, vertical_ = 0, horizontal_ = 0;
    std::size_t head_ = 0; ///< the newest value
    float min_ = 0, max_ = 0;
    std::string format_;
};

/// Video settings and the factory of textures and viewports.
class Video : public Bag {
public:
    explicit Video(UiEngine& engine) : Bag("Video"), engine(engine) {}
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    UiEngine& engine;
    std::vector<std::shared_ptr<Viewport>> viewports; ///< drawn in this order
};

/// The game's window: its size and options, and where key and mouse events
/// go (addInputTarget).
class Window : public Bag {
public:
    explicit Window(UiEngine& engine);
    Value get(script::Interpreter& in, const std::string& name) override;
    void set(script::Interpreter& in, const std::string& name, const Value& value) override;
    bool call(script::Interpreter& in, const std::string& name, const std::vector<Value>& args, Value& result) override;
    UiEngine& engine;
    std::shared_ptr<Video> video;
    std::vector<std::weak_ptr<Desktop>> inputTargets;
    bool made = false; ///< init() was called
};

} // namespace ocim::ui
