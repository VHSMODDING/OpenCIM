// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace ocim {

// Shared by the vertex and fragment stages: the same broad waves displace
// the mesh and tilt its reflected sky. The native normal maps supply detail.
inline constexpr const char* kWaterSurface = R"glsl(
uniform sampler2D uWaterState;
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
vec3 broadWaterWaves(vec2 p) {
    ivec2 size = textureSize(uHeight, 0);
    vec2 g = p / uCellSize;
    ivec2 c = ivec2(floor(g));
    vec2 f = fract(g);
    float h00 = float(texelFetch(uHeight, clamp(c, ivec2(0), size - 1), 0).r);
    float h10 = float(texelFetch(uHeight, clamp(c + ivec2(1,0), ivec2(0), size - 1), 0).r);
    float h01 = float(texelFetch(uHeight, clamp(c + ivec2(0,1), ivec2(0), size - 1), 0).r);
    float h11 = float(texelFetch(uHeight, clamp(c + ivec2(1,1), ivec2(0), size - 1), 0).r);
    float depth = max(0.0, (float(uWaterUnits) - mix(mix(h00,h10,f.x), mix(h01,h11,f.x), f.y)) * (3.0/256.0));
    // A profile belongs to a whole connected water body.
    uint kind = texelFetch(uWaterKinds, clamp(c, ivec2(0), textureSize(uWaterKinds,0)-1), 0).r;
    float amplitude = kind == 2u ? 0.16 : (kind == 1u ? 0.025 : 0.045);
    float wind = clamp(uWaterWind, 0.25, 2.5);
    amplitude *= smoothstep(0.0, 2.5, depth) * wind;
    vec2 d1 = vec2(0.85, 0.53), d2 = vec2(-0.38, 0.925);
    float k1 = kind == 2u ? 0.12 : 0.25;
    float k2 = 0.34;
    float p1 = dot(p, d1) * k1 - uTime * sqrt(9.81 * k1);
    float p2 = dot(p, d2) * k2 - uTime * sqrt(9.81 * k2) * 0.85;
    return vec3(amplitude * (sin(p1) + 0.38 * sin(p2)),
                amplitude * (cos(p1) * k1 * d1 + 0.38 * cos(p2) * k2 * d2));
}
)glsl";

} // namespace ocim
