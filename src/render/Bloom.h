// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "render/Gl.h"
#include "render/Shader.h"

#include <array>
#include <chrono>

namespace ocim {

/// What the final pass does with the picture.
struct BloomParams {
    float saturation = 1.0f;       ///< MAIN.$saturation times the menu's
    float saturationWeight = 1.0f; ///< 0: grey at the start of a scenario
    float lightness = 0.9f;        ///< never set by the game's scripts
    /// Lowest exposure used (OpenCiM's): with the day and night cycle, the
    /// original's automatic exposure would turn the night into day.
    float exposureFloor = 0.0f;
    float strength = 1.0f;        ///< reduce veiling glare during the night cycle
    /// Measure this frame's picture at once and use it, instead of adapting
    /// over a second: one-frame pictures (screenshots).
    bool settle = false;
};

/// The original's "HDR lighting" (gsBloomEffect_OGL in GSystem.dll, input
/// 0x100352a0, output 0x100316d0, shaders/bloom): the scene, lit linearly in
/// a floating point picture, gives the square of its colours to four blurred
/// levels of 512x256 to 64x32; the root mean square of the red of the
/// smallest level is the measured light m; the exposure E follows it with a
/// half-life of one second. The final pass shows (scene + bloom) times
/// lightness / (3E + 0.1), with the location's saturation and a soft clip
/// of highlights that retains their hue. Night uses a reduced bloom strength.
class Bloom {
public:
    Bloom();
    ~Bloom();
    Bloom(const Bloom&) = delete;
    Bloom& operator=(const Bloom&) = delete;

    /// Draws `scene` (a texture of `width` x `height`) into the framebuffer
    /// `out`, over (0, 0, outWidth, outHeight). False when unavailable: the
    /// caller then shows the scene as it is.
    bool apply(GLuint scene, int width, int height, GLuint out, int outWidth, int outHeight, const BloomParams& params);
    /// Starts over from the original's first value (a new city).
    void reset() { fresh_ = true; }

private:
    bool create();
    void quad(const Shader& shader, GLuint texture0, GLuint texture1 = 0);

    Shader scale_, blur_, add_, adapt_, final_;
    static constexpr int kLevels = 4;
    std::array<GLuint, kLevels> aTexture_{}, aTarget_{}, bTexture_{}, bTarget_{};
    /// E, the script field `scale`, of this frame and of the one before: one
    /// pixel each. It stays on the graphics card: reading the measure back,
    /// even through a buffer, waits for the whole frame on macOS.
    std::array<GLuint, 2> exposureTexture_{}, exposureTarget_{};
    int current_ = 0;
    bool fresh_ = true; ///< starts from 0.5, as the engine
    GLuint vao_ = 0;
    bool ready_ = false, failed_ = false;
    std::chrono::steady_clock::time_point last_{};
};

} // namespace ocim
