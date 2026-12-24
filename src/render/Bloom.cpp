// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/Bloom.h"
#include "core/Log.h"

#include <algorithm>
#include <cmath>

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

// The measure m of the smallest level, all of it: the root mean square of its
// red (glGetTexImage in the engine). The exposure then goes towards it.
constexpr const char* kAdapt = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTexture0, uTexture1; // the smallest level, the exposure before
uniform vec4 uCustom; // share of the way to m, exposure to start from (or -1)
void main() {
    ivec2 size = textureSize(uTexture0, 0);
    float sum = 0.0;
    for (int y = 0; y < size.y; ++y)
        for (int x = 0; x < size.x; ++x) sum += texelFetch(uTexture0, ivec2(x, y), 0).r;
    float m = sqrt(max(sum, 0.0) / float(size.x * size.y));
    if (m > 100000.0 || !(m > 0.0)) m = 1.0;
    float e = uCustom.y >= 0.0 ? uCustom.y : texelFetch(uTexture1, ivec2(0), 0).r;
    e = uCustom.x >= 1.0 ? m : e + uCustom.x * (m - e);
    if (!(e > 0.0 && e <= 100000.0)) e = 1.0;
    oColor = vec4(e);
}
)";

// Exposure and saturation, with a shared highlight shoulder to retain the
// colour and texture of illuminated stone instead of bleaching it to white.
constexpr const char* kFinal = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTexture0, uTexture1, uExposure;
uniform vec2 uBloomScale;
uniform float uExposureFloor;
uniform vec4 uCustom; // lightness, saturation, (1 - saturation) * weight, bloom strength
void main() {
    float gain = uCustom.x / (max(texelFetch(uExposure, ivec2(0), 0).r, uExposureFloor) * 3.0 + 0.1);
    vec3 c = (texture(uTexture0, vUv).rgb + texture(uTexture1, vUv * uBloomScale).rgb * uCustom.w) * gain;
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

GLuint makeLevel(int width, int height, GLuint& texture, GLint format = GL_RGBA16F) {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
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

} // namespace

Bloom::Bloom() : scale_("", kVertex, kScale), blur_("", kVertex, kBlur), add_("", kVertex, kAdd), adapt_("", kVertex, kAdapt), final_("", kVertex, kFinal) {}

Bloom::~Bloom() {
    for (int i = 0; i < kLevels; ++i) {
        if (aTarget_[i]) gl::DeleteFramebuffers(1, &aTarget_[i]);
        if (bTarget_[i]) gl::DeleteFramebuffers(1, &bTarget_[i]);
        if (aTexture_[i]) glDeleteTextures(1, &aTexture_[i]);
        if (bTexture_[i]) glDeleteTextures(1, &bTexture_[i]);
    }
    for (int i = 0; i < 2; ++i) {
        if (exposureTarget_[i]) gl::DeleteFramebuffers(1, &exposureTarget_[i]);
        if (exposureTexture_[i]) glDeleteTextures(1, &exposureTexture_[i]);
    }
    if (vao_) gl::DeleteVertexArrays(1, &vao_);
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
    for (int i = 0; i < 2; ++i) {
        exposureTarget_[i] = makeLevel(1, 1, exposureTexture_[i], GL_R32F);
        if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            log::warning("Bloom initialization failed!");
            failed_ = true;
            return false;
        }
    }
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
    const float towards = params.settle ? 1.0f : dt >= 0.0001f ? 1.0f - std::pow(0.5f, std::min(dt, 0.05f)) : 0.0f;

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

    // The exposure follows the light of the smallest level.
    const int before = current_;
    current_ ^= 1;
    gl::BindFramebuffer(GL_FRAMEBUFFER, exposureTarget_[current_]);
    glViewport(0, 0, 1, 1);
    adapt_.use();
    adapt_.set("uUvScale", Vec2{1, 1});
    adapt_.set("uCustom", towards, fresh_ ? 0.5f : -1.0f, 0.0f, 0.0f);
    quad(adapt_, aTexture_[kLevels - 1], exposureTexture_[before]);
    fresh_ = false;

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
    final_.set("uExposureFloor", params.exposureFloor);
    gl::ActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, exposureTexture_[current_]);
    final_.set("uExposure", 2);
    final_.set("uCustom", params.lightness, params.saturation,
               (1.0f - params.saturation) * params.saturationWeight, params.strength);
    quad(final_, scene, bTexture_[0]);
    gl::ActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    gl::ActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::BindVertexArray(0);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    return true;
}

} // namespace ocim
