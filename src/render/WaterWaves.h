// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace ocim {

// Shared by the vertex and fragment stages: the same simulated waves displace
// the mesh and tilt its reflected sky. The native normal maps supply detail.
inline constexpr const char* kWaterSurface = R"glsl(
uniform sampler2D uWaterState, uWaterExposure;
uniform usampler2D uWaterKinds;
uniform isampler2D uHeight;
uniform usampler2D uAttributes;
uniform float uCellSize, uWaterSpacing, uTime, uWaterWind;
uniform int uWaterUnits;
uniform vec2 uSize;
uniform float uLevel;

vec4 waterState(vec2 p) {
    return texture(uWaterState, (p / uWaterSpacing + 0.5) / vec2(textureSize(uWaterState, 0)));
}
vec2 waterConditions(vec2 p) {
    return texture(uWaterExposure, (p / uWaterSpacing + 0.5) / vec2(textureSize(uWaterExposure, 0))).rg;
}

// Longer waves on broad reaches. Sum travelling components directly so that
// the slope and the displacement share phase even at different camera scales.
vec3 swell(vec2 p, float openness, uint kind) {
    if (openness <= 0.0) return vec3(0.0);
    const vec2 wave[8] = vec2[8](
        vec2(0.091, 0.042), vec2(0.119, -0.021), vec2(0.102, 0.109), vec2(0.173, 0.023),
        vec2(0.147, 0.142), vec2(0.233, -0.066), vec2(0.256, 0.121), vec2(0.189, 0.269));
    vec3 result = vec3(0.0);
    for (int i = 0; i < 8; ++i) {
        vec2 k = wave[i];
        float f = length(k);
        float phase = dot(k, p) - uTime * sqrt(9.81 * f) + float(i*i+1) * 2.173;
        result += vec3(sin(phase), k * cos(phase)) / f;
    }
    float strength = kind == 2u ? 0.016 : (kind == 1u ? 0.003 : 0.009);
    return result * (strength * openness * sqrt(clamp(uWaterWind, 0.0, 3.5)));
}
)glsl";

} // namespace ocim
