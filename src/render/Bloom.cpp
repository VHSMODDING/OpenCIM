// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/Bloom.h"
#include "core/Log.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace ocim {
namespace {

// The passes of shaders/bloom, written again for OpenGL 4.1. A triangle over
// the viewport; the coordinates reach uUvScale at its far edges.
constexpr const char* kVertex = R"(
out vec2 vUv;
uniform vec2 uUvScale;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p * uUvScale;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// scale.fragment: four taps, their sum squared and divided by 16, that is the
// square of their mean: bright parts stand out.
constexpr const char* kScale = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTexture0;
uniform vec2 uOffset;
void main() {
    vec4 c = texture(uTexture0, vUv - uOffset);
    c += texture(uTexture0, vUv + vec2(uOffset.x, -uOffset.y));
    c += texture(uTexture0, vUv + vec2(-uOffset.x, uOffset.y));
    c += texture(uTexture0, vUv + uOffset);
    oColor = c * c * 0.0625;
}
)";

// blur.fragment: six taps along one axis, not beyond the written part.
constexpr const char* kBlur = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTexture0;
uniform vec4 uCustom; // offset, end of the written part
void main() {
    vec2 o = uCustom.xy, end = uCustom.zw;
    vec4 c = texture(uTexture0, vUv - o * 4.153846) * 0.019052;
    c += texture(uTexture0, vUv - o * 2.307692) * 0.174646;
    c += texture(uTexture0, vUv - o * 0.631579) * 0.306302;
    c += texture(uTexture0, min(vUv + o * 0.631579, end)) * 0.306302;
    c += texture(uTexture0, min(vUv + o * 2.307692, end)) * 0.174646;
    c += texture(uTexture0, min(vUv + o * 4.153846, end)) * 0.019052;
    oColor = c;
}
)";

// add.fragment: the four levels, the sharpest weighing most.
constexpr const char* kAdd = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTexture0, uTexture1, uTexture2, uTexture3;
void main() {
    oColor = texture(uTexture0, vUv) * 0.40 + texture(uTexture1, vUv) * 0.30 +
             texture(uTexture2, vUv) * 0.20 + texture(uTexture3, vUv) * 0.10;
}
)";

// Exposure and saturation, with a shared highlight shoulder to retain the
// colour and texture of illuminated stone instead of bleaching it to white.
constexpr const char* kFinal = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTexture0, uTexture1;
uniform vec2 uBloomScale;
uniform vec4 uCustom; // gain, saturation, (1 - saturation) * weight, bloom strength
void main() {
    vec3 c = (texture(uTexture0, vUv).rgb + texture(uTexture1, vUv * uBloomScale).rgb * uCustom.w) * uCustom.x;
    float low = min(min(c.r, c.g), c.b), high = max(max(c.r, c.g), c.b);
    c = mix(vec3((high + low) * 0.5), c, uCustom.y + uCustom.z * (high - low));
    c = max(c, vec3(0.0));
    float peak = max(c.r, max(c.g, c.b));
    if (peak > 0.75) {
        float exposed = 0.75 + 0.25 * (1.0 - exp(-(peak - 0.75) / 0.25));
        c *= exposed / peak;
    }
    oColor = vec4(c, 1.0);
}
)";

constexpr int kWidth = 512, kHeight = 256; // of the first level, each next one half

GLuint makeLevel(int width, int height, GLuint& texture) {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GLuint target = 0;
    gl::GenFramebuffers(1, &target);
    gl::BindFramebuffer(GL_FRAMEBUFFER, target);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return target;
    // Cleared once, as the engine: what lies outside the written part stays 0
    // and counts in the measure.
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    return target;
}

/// The root mean square of the red channel of the smallest level.
float measure(const float* red, int count) {
    double sum = 0;
    for (int i = 0; i < count; ++i) sum += red[i];
    const float m = static_cast<float>(std::sqrt(std::max(0.0, sum) / count));
    return m > 100000.0f || !(m > 0.0f) ? 1.0f : m;
}

} // namespace

Bloom::Bloom() : scale_("", kVertex, kScale), blur_("", kVertex, kBlur), add_("", kVertex, kAdd), final_("", kVertex, kFinal) {}

Bloom::~Bloom() {
    for (int i = 0; i < kLevels; ++i) {
        if (aTarget_[i]) gl::DeleteFramebuffers(1, &aTarget_[i]);
        if (bTarget_[i]) gl::DeleteFramebuffers(1, &bTarget_[i]);
        if (aTexture_[i]) glDeleteTextures(1, &aTexture_[i]);
        if (bTexture_[i]) glDeleteTextures(1, &bTexture_[i]);
    }
    if (readBuffer_[0]) gl::DeleteBuffers(2, readBuffer_.data());
    if (vao_) gl::DeleteVertexArrays(1, &vao_);
}

void Bloom::reset() {
    exposure_ = 0.5f;
    measured_ = 0.0f;
    last_ = {};
}

bool Bloom::create() {
    if (ready_ || failed_) return ready_;
    for (int i = 0; i < kLevels; ++i) {
        aTarget_[i] = makeLevel(kWidth >> i, kHeight >> i, aTexture_[i]);
        const bool a = gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        bTarget_[i] = makeLevel(kWidth >> i, kHeight >> i, bTexture_[i]);
        if (!a || gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            log::warning("Bloom initialization failed!"); // the engine's own message
            failed_ = true;
            return false;
        }
    }
    const int levelPixels = (kWidth >> (kLevels - 1)) * (kHeight >> (kLevels - 1));
    gl::GenBuffers(2, readBuffer_.data());
    for (const GLuint b : readBuffer_) {
        gl::BindBuffer(GL_PIXEL_PACK_BUFFER, b);
        gl::BufferData(GL_PIXEL_PACK_BUFFER, levelPixels * static_cast<GLsizeiptr>(sizeof(float)), nullptr, GL_STREAM_READ);
    }
    gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    gl::GenVertexArrays(1, &vao_);
    ready_ = true;
    return true;
}

void Bloom::quad(const Shader& shader, GLuint texture0, GLuint texture1) {
    gl::ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture0);
    shader.set("uTexture0", 0);
    if (texture1) {
        gl::ActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, texture1);
        shader.set("uTexture1", 1);
        gl::ActiveTexture(GL_TEXTURE0);
    }
    gl::BindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

bool Bloom::apply(GLuint scene, int width, int height, GLuint out, int outWidth, int outHeight, const BloomParams& params) {
    if (!scene || width <= 0 || height <= 0 || !create()) return false;

    // The tick before the frame (W:0x100318d0): E approaches the last
    // measure with a half-life of one second.
    const auto now = std::chrono::steady_clock::now();
    const float dt = last_ == std::chrono::steady_clock::time_point{} ? 0.0f : std::chrono::duration<float>(now - last_).count();
    last_ = now;
    if (dt >= 0.0001f) {
        exposure_ += (1.0f - std::pow(0.5f, std::min(dt, 0.05f))) * (measured_ - exposure_);
        if (!(exposure_ > 0.0f && exposure_ <= 100000.0f)) exposure_ = 1.0f;
    }

    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    // The written part of the 2:1 levels keeps the picture's proportions.
    float bx = 1, by = 1;
    if (2.0f * static_cast<float>(height) < static_cast<float>(width)) by = 2.0f * static_cast<float>(height) / static_cast<float>(width);
    else bx = static_cast<float>(width) / (2.0f * static_cast<float>(height));
    const auto into = [&](GLuint target, int level) {
        gl::BindFramebuffer(GL_FRAMEBUFFER, target);
        glViewport(0, 0, static_cast<int>(bx * static_cast<float>(kWidth >> level)), static_cast<int>(by * static_cast<float>(kHeight >> level)));
    };

    // The scene's light, squared, into the first level.
    into(aTarget_[0], 0);
    scale_.use();
    scale_.set("uUvScale", Vec2{1, 1});
    scale_.set("uOffset", Vec2{1.0f / 2048, 1.0f / 1024});
    quad(scale_, scene);
    // Each level blurred across then down; each next one from the one above.
    blur_.use();
    blur_.set("uUvScale", Vec2{bx, by});
    for (int i = 0; i < kLevels; ++i) {
        const float w = static_cast<float>(kWidth >> i), h = static_cast<float>(kHeight >> i);
        into(bTarget_[i], i);
        blur_.set("uCustom", 1.0f / w, 0.0f, bx, by);
        quad(blur_, aTexture_[i == 0 ? 0 : i - 1]);
        into(aTarget_[i], i);
        blur_.set("uCustom", 0.0f, 1.0f / h, bx, by);
        quad(blur_, bTexture_[i]);
    }

    // The measure of the smallest level, all of it (glGetTexImage in the
    // engine). Read back without waiting: it is used a frame later.
    const int levelWidth = kWidth >> (kLevels - 1), levelHeight = kHeight >> (kLevels - 1);
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, aTarget_[kLevels - 1]);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    if (params.settle) {
        std::vector<float> red(static_cast<std::size_t>(levelWidth * levelHeight));
        glReadPixels(0, 0, levelWidth, levelHeight, GL_RED, GL_FLOAT, red.data());
        measured_ = exposure_ = measure(red.data(), levelWidth * levelHeight);
    } else {
        const int done = nextRead_ ^ 1;
        if (reading_[done]) {
            gl::BindBuffer(GL_PIXEL_PACK_BUFFER, readBuffer_[done]);
            if (const auto* red = static_cast<const float*>(gl::MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, levelWidth * levelHeight * static_cast<GLsizeiptr>(sizeof(float)), GL_MAP_READ_BIT))) {
                measured_ = measure(red, levelWidth * levelHeight);
                gl::UnmapBuffer(GL_PIXEL_PACK_BUFFER);
            }
            reading_[done] = false;
        }
        gl::BindBuffer(GL_PIXEL_PACK_BUFFER, readBuffer_[nextRead_]);
        glReadPixels(0, 0, levelWidth, levelHeight, GL_RED, GL_FLOAT, nullptr);
        reading_[nextRead_] = true;
        nextRead_ = done;
        gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }

    // The levels together.
    into(bTarget_[0], 0);
    add_.use();
    add_.set("uUvScale", Vec2{bx, by});
    for (int i = 0; i < kLevels; ++i) {
        gl::ActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, aTexture_[i]);
    }
    add_.set("uTexture0", 0);
    add_.set("uTexture1", 1);
    add_.set("uTexture2", 2);
    add_.set("uTexture3", 3);
    gl::BindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    for (int i = kLevels - 1; i >= 0; --i) {
        gl::ActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    // The picture.
    gl::BindFramebuffer(GL_FRAMEBUFFER, out);
    glViewport(0, 0, outWidth, outHeight);
    final_.use();
    final_.set("uUvScale", Vec2{1, 1});
    final_.set("uBloomScale", Vec2{bx, by});
    const float e = std::max(exposure_, params.exposureFloor);
    final_.set("uCustom", params.lightness / (e * 3.0f + 0.1f), params.saturation,
               (1.0f - params.saturation) * params.saturationWeight, params.strength);
    quad(final_, scene, bTexture_[0]);
    gl::ActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::BindVertexArray(0);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    return true;
}

} // namespace ocim
