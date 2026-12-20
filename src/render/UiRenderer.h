// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "render/Shader.h"
#include "render/TextureCache.h"
#include "ui/UiEngine.h"

#include <functional>
#include <memory>
#include <vector>

namespace ocim {

/// Draws the game's interface (ui::UiEngine's display tree): coloured and
/// textured rectangles, borders and bitmap text, in window points.
class UiRenderer {
public:
    explicit UiRenderer(TextureCache& textures);
    ~UiRenderer();
    UiRenderer(const UiRenderer&) = delete;
    UiRenderer& operator=(const UiRenderer&) = delete;

    /// `width` x `height` points drawn on `pixelsW` x `pixelsH` pixels.
    /// `clear`: paint the window black first (no 3D view under it).
    void draw(ui::UiEngine& engine, int width, int height, int pixelsW, int pixelsH, bool clear);

    /// Draws the 3D scene of a viewport of the interface (not the city's, as
    /// the trams of the main menu) in a rectangle of the window: pixels from
    /// the bottom left. Returns false when it has nothing to draw.
    using SceneDrawer = std::function<bool(const ui::Viewport& viewport, int x, int y, int width, int height)>;
    void setSceneDrawer(SceneDrawer drawer) { sceneDrawer_ = std::move(drawer); }

    /// Draws what a viewport sees into the picture of a render target
    /// (`new_textureTarget`) of `width` x `height` pixels, and gives its GL
    /// texture, 0 when there is nothing to draw.
    using TargetDrawer = std::function<GLuint(const ui::Viewport& viewport, int width, int height)>;
    void setTargetDrawer(TargetDrawer drawer) { targetDrawer_ = std::move(drawer); }

private:
    struct Vertex {
        float x, y, u, v;
        std::uint32_t colour; // RGBA bytes
    };
    struct Clip {
        float x0, y0, x1, y1;
    };
    void control(ui::UiEngine& engine, const std::shared_ptr<ui::Control>& c, double ox, double oy, float opacity, Clip clip);
    void quad(GLuint texture, bool repeat, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, std::uint32_t argb,
              float opacity);
    void turnedQuad(GLuint texture, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, std::uint32_t argb, float opacity,
                    float angle);
    void line(float x0, float y0, float x1, float y1, std::uint32_t argb, float opacity, float width = 1);
    void text(const ui::TextStyle& style, const std::string& text, float x, float y, float opacity);
    void flush();
    void setClip(const Clip& c);
    void begin(); ///< the state the interface is drawn with

    TextureCache& textures_;
    std::unique_ptr<Shader> shader_;
    GLuint vao_ = 0, vbo_ = 0;
    std::vector<Vertex> batch_;
    GLuint batchTexture_ = 0, batchMask_ = 0, mask_ = 0;
    bool batchRepeat_ = false;
    bool logo_ = false, batchLogo_ = false;
    int width_ = 0, height_ = 0, pixelsW_ = 0, pixelsH_ = 0;
    Clip clip_{};
    double time_ = 0;
    SceneDrawer sceneDrawer_;
    TargetDrawer targetDrawer_;
};

} // namespace ocim
