// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/UiRenderer.h"

#include "ui/Text.h"

#include <algorithm>
#include <cmath>

namespace ocim {

namespace {

const char* kVertex = R"(
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 colour;
uniform vec2 screen;
out vec2 vUv;
out vec4 vColour;
void main() {
    vUv = uv;
    vColour = colour;
    gl_Position = vec4(position.x / screen.x * 2.0 - 1.0, 1.0 - position.y / screen.y * 2.0, 0.0, 1.0);
}
)";

const char* kFragment = R"(
in vec2 vUv;
in vec4 vColour;
uniform sampler2D image;
out vec4 colour;
void main() {
    colour = texture(image, vUv) * vColour;
}
)";

/// ARGB (the scripts' colours) to the RGBA bytes of a vertex, with opacity.
std::uint32_t rgba(std::uint32_t argb, float opacity) {
    const auto a = static_cast<std::uint32_t>(std::lround(static_cast<float>(argb >> 24) * std::clamp(opacity, 0.0f, 1.0f)));
    const std::uint32_t r = argb >> 16 & 0xFF, g = argb >> 8 & 0xFF, b = argb & 0xFF;
    return r | g << 8 | b << 16 | a << 24;
}

/// Scroll areas (ui.script's createScrollArea, which gives them a scroll
/// bar) keep their content inside; other controls let children overflow, as
/// the menu buttons' icons do (assumed rule).
bool clipsChildren(const ui::Control& c) { return c.variables.contains("scrollBar"); }

} // namespace

UiRenderer::UiRenderer(TextureCache& textures) : textures_(textures), shader_(std::make_unique<Shader>("", kVertex, kFragment)) {
    gl::GenVertexArrays(1, &vao_);
    gl::GenBuffers(1, &vbo_);
    gl::BindVertexArray(vao_);
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo_);
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, x)));
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, u)));
    gl::EnableVertexAttribArray(2);
    gl::VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, colour)));
    gl::BindVertexArray(0);
}

UiRenderer::~UiRenderer() {
    gl::DeleteBuffers(1, &vbo_);
    gl::DeleteVertexArrays(1, &vao_);
}

void UiRenderer::flush() {
    if (batch_.empty()) return;
    glBindTexture(GL_TEXTURE_2D, batchTexture_);
    const GLint wrap = batchRepeat_ ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo_);
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(batch_.size() * sizeof(Vertex)), batch_.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(batch_.size()));
    batch_.clear();
}

void UiRenderer::setClip(const Clip& c) {
    flush();
    clip_ = c;
    const float sx = static_cast<float>(pixelsW_) / static_cast<float>(width_), sy = static_cast<float>(pixelsH_) / static_cast<float>(height_);
    const auto x0 = static_cast<GLint>(std::floor(c.x0 * sx)), x1 = static_cast<GLint>(std::ceil(c.x1 * sx));
    const auto y0 = static_cast<GLint>(std::floor(c.y0 * sy)), y1 = static_cast<GLint>(std::ceil(c.y1 * sy));
    glScissor(x0, pixelsH_ - y1, std::max(0, x1 - x0), std::max(0, y1 - y0));
}

void UiRenderer::quad(GLuint texture, bool repeat, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
                      std::uint32_t argb, float opacity) {
    const std::uint32_t c = rgba(argb, opacity);
    if ((c >> 24) == 0) return;
    if (x1 < clip_.x0 || x0 > clip_.x1 || y1 < clip_.y0 || y0 > clip_.y1) return;
    if (texture != batchTexture_ || repeat != batchRepeat_) {
        flush();
        batchTexture_ = texture;
        batchRepeat_ = repeat;
    }
    batch_.push_back({x0, y0, u0, v0, c});
    batch_.push_back({x1, y0, u1, v0, c});
    batch_.push_back({x1, y1, u1, v1, c});
    batch_.push_back({x0, y0, u0, v0, c});
    batch_.push_back({x1, y1, u1, v1, c});
    batch_.push_back({x0, y1, u0, v1, c});
}

void UiRenderer::line(float x0, float y0, float x1, float y1, std::uint32_t argb, float opacity) {
    // One point wide: the middle of the pixels it crosses.
    const std::uint32_t c = rgba(argb, opacity);
    const float length = std::hypot(x1 - x0, y1 - y0);
    if ((c >> 24) == 0 || length < 0.001f) return;
    const GLuint white = textures_.white().id;
    if (white != batchTexture_ || batchRepeat_) {
        flush();
        batchTexture_ = white;
        batchRepeat_ = false;
    }
    const float nx = -(y1 - y0) / length * 0.5f, ny = (x1 - x0) / length * 0.5f;
    const Vertex a{x0 + nx, y0 + ny, 0, 0, c}, b{x1 + nx, y1 + ny, 0, 0, c}, d{x1 - nx, y1 - ny, 0, 0, c}, e{x0 - nx, y0 - ny, 0, 0, c};
    for (const Vertex& v : {a, b, d, a, d, e}) batch_.push_back(v);
}

void UiRenderer::text(const ui::TextStyle& style, const std::string& text, float x, float y, float opacity) {
    if (!style.font) return;
    for (const ui::PlacedGlyph& g : ui::layoutText(style, text, 0, 0, ui::AlignLeft).glyphs) {
        const auto page = static_cast<std::size_t>(g.page);
        if (page >= style.font->pages.size()) continue;
        const float gx = std::round(x + g.x), gy = std::round(y + g.y);
        quad(textures_.get(style.font->pages[page]).id, false, gx, gy, gx + g.w, gy + g.h, g.u0, g.v0, g.u1, g.v1, style.color, opacity);
    }
}

void UiRenderer::draw(ui::UiEngine& engine, int width, int height, int pixelsW, int pixelsH, bool clear) {
    width_ = std::max(width, 1);
    height_ = std::max(height, 1);
    pixelsW_ = pixelsW;
    pixelsH_ = pixelsH;
    time_ = static_cast<double>(engine.frame()) / 60.0;
    glViewport(0, 0, pixelsW, pixelsH);
    if (clear) {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
    const auto window = engine.window();
    if (!window) return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    shader_->use();
    shader_->set("screen", Vec2{static_cast<float>(width_), static_cast<float>(height_)});
    shader_->set("image", 0);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::BindVertexArray(vao_);
    batchTexture_ = 0;
    setClip({0, 0, static_cast<float>(width_), static_cast<float>(height_)});
    for (const auto& v : window->video->viewports)
        if (v->visible && !v->destroyed) control(engine, v, 0, 0, 1, clip_);
    flush();
    glDisable(GL_SCISSOR_TEST);
    gl::BindVertexArray(0);
}

void UiRenderer::control(ui::UiEngine& engine, const std::shared_ptr<ui::Control>& c, double ox, double oy, float opacity, Clip clip) {
    const auto x0 = static_cast<float>(ox + c->left), y0 = static_cast<float>(oy + c->top);
    const float x1 = x0 + static_cast<float>(c->width), y1 = y0 + static_cast<float>(c->height);
    opacity *= std::clamp(c->visibility, 0.0f, 1.0f);
    if (opacity <= 0.001f) return;
    const GLuint white = textures_.white().id;
    const bool viewport = std::dynamic_pointer_cast<ui::Viewport>(c) != nullptr;
    c->syncImage();

    if (!viewport || !c->image.empty()) {
        std::uint32_t back = c->background;
        if (c->hotBackground && engine.hovered() == c) back = c->hotBackground;
        if (!c->image.empty()) {
            const TextureCache::Texture& t = textures_.get(c->image);
            const float u0 = c->cropLeft, v0 = c->cropTop;
            const float u1 = u0 + c->cropWidth * c->tileX, v1 = v0 + c->cropHeight * c->tileY;
            const bool repeat = std::min(u0, u1) < -0.001f || std::max(u0, u1) > 1.001f || std::min(v0, v1) < -0.001f || std::max(v0, v1) > 1.001f;
            quad(t.id, repeat, x0, y0, x1, y1, u0, v0, u1, v1, back ? back : 0xFFFFFFFF, opacity);
        } else if (back >> 24) {
            quad(white, false, x0, y0, x1, y1, 0, 0, 1, 1, back, opacity);
        }
    }
    if (c->borderWidth > 0 && (c->borderColor >> 24)) {
        const float b = c->borderWidth;
        if (c->borderSides & 1) quad(white, false, x0, y0, x1, y0 + b, 0, 0, 1, 1, c->borderColor, opacity);
        if (c->borderSides & 2) quad(white, false, x0, y1 - b, x1, y1, 0, 0, 1, 1, c->borderColor, opacity);
        if (c->borderSides & 4) quad(white, false, x0, y0, x0 + b, y1, 0, 0, 1, 1, c->borderColor, opacity);
        if (c->borderSides & 8) quad(white, false, x1 - b, y0, x1, y1, 0, 0, 1, 1, c->borderColor, opacity);
    }
    if (const auto g = std::dynamic_pointer_cast<ui::GraphControl>(c)) {
        const auto drawing = g->drawing();
        for (const auto& l : drawing.lines) line(x0 + l.x0, y0 + l.y0, x0 + l.x1, y0 + l.y1, l.color, opacity);
        for (const auto& l : drawing.labels) {
            const float w = c->style.font && l.right ? ui::layoutText(c->style, l.text, 0, 0, ui::AlignLeft).width : 0;
            text(c->style, l.text, x0 + l.x - w, y0 + l.y - c->style.height * 0.5f, opacity);
        }
    }
    if (c->style.font && !c->text.empty()) {
        const ui::TextLayout l = c->layout(engine.interpreter());
        const float tx = x0 + c->marginLeft, ty = y0 + c->marginTop;
        const auto glyphs = [&](float dx, float dy, std::uint32_t colour, bool shadow) {
            for (const ui::PlacedGlyph& g : l.glyphs) {
                const auto page = static_cast<std::size_t>(g.page);
                if (page >= c->style.font->pages.size()) continue;
                const GLuint t = textures_.get(c->style.font->pages[page]).id;
                quad(t, false, std::round(tx + g.x + dx), std::round(ty + g.y + dy), std::round(tx + g.x + dx) + g.w, std::round(ty + g.y + dy) + g.h,
                     g.u0, g.v0, g.u1, g.v1, shadow || !g.color ? colour : g.color, opacity);
            }
        };
        if (c->shadowColor >> 24) glyphs(c->shadowX, c->shadowY, c->shadowColor, true);
        glyphs(0, 0, c->style.color, false);
    }
    if (const auto e = std::dynamic_pointer_cast<ui::EditControl>(c); e && engine.active() == c) {
        // The caret, after the text before selStart, blinking.
        if (std::fmod(time_, 2 * std::max(e->blinkSpeed, 0.1)) < std::max(e->blinkSpeed, 0.1)) {
            ui::TextStyle style = c->style;
            const std::string before = c->text.substr(0, static_cast<std::size_t>(std::clamp<std::int64_t>(e->selStart, 0, static_cast<std::int64_t>(c->text.size()))));
            const float w = style.font ? ui::layoutText(style, before + "|", 0, 0, ui::AlignLeft).width : 0;
            const float caretX = x0 + c->marginLeft + std::max(0.0f, w - 2), h = style.height;
            float top = y0 + c->marginTop;
            if (c->textAlign & ui::AlignMiddle) top = y0 + (static_cast<float>(c->height) - h) * 0.5f;
            quad(white, false, caretX, top, caretX + 1, top + h, 0, 0, 1, 1, e->caretColor, opacity);
        }
    }

    Clip inner = clip;
    if (clipsChildren(*c)) {
        inner = {std::max(clip.x0, x0), std::max(clip.y0, y0), std::min(clip.x1, x1), std::min(clip.y1, y1)};
        if (inner.x1 <= inner.x0 || inner.y1 <= inner.y0) return;
        setClip(inner);
    }
    for (const auto& m : c->children) {
        const auto child = std::dynamic_pointer_cast<ui::Control>(m);
        if (child && child->visible && !child->destroyed) control(engine, child, x0, y0, opacity, inner);
    }
    if (clipsChildren(*c)) setClip(clip);
}

} // namespace ocim
