// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/CityRenderer.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"
#include "formats/Skeleton.h"
#include "game/WalkCycle.h"

#include <cstddef>
#include <iterator>
#include <limits>
#include <map>

namespace ocim {
namespace {

constexpr std::uint32_t kChunkCells = 64;

// Textures of the ground, in the order of the samplers below. The names come
// from the game's engine.script.
constexpr const char* kGroundTextures[] = {
    "terrain",     "terrain-damage-combined", "seafloor",       "cliff",          "field01",          "field02",
    "pavement_test", "ind_concrete",          "paving",         "paving_checker", "paving_arches",    "concreteplates",   "concreteplates03",
    "concreteplates04"};
static_assert(std::size(kGroundTextures) == CityRenderer::kGroundTextureCount);

constexpr const char* kCommon = R"(
uniform mat4 uViewProjection;
uniform vec3 uEye;
uniform vec2 uFog; // start, length
uniform float uFogStrength;
uniform vec3 uFogColor;
uniform vec3 uToSun;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform float uDarkness;
uniform mat4 uShadowMatrix;
uniform sampler2DShadow uShadowMap;
uniform bool uShadows;
uniform sampler2D uStreetLightMap;
uniform bool uStreetLights;
uniform float uStreetLightCell;
uniform int uEmergencyLightCount;
uniform vec4 uEmergencyLightPosition[6]; // world position, range
uniform vec3 uEmergencyLightColor[6];

vec3 emergencyLighting(vec3 position, vec3 normal) {
    vec3 result = vec3(0.0);
    for (int i = 0; i < uEmergencyLightCount; ++i) {
        vec4 lamp = uEmergencyLightPosition[i];
        vec3 delta = lamp.xyz - position;
        float distance = length(delta);
        if (distance >= lamp.w) continue;
        float falloff = (1.0 - smoothstep(lamp.w * 0.2, lamp.w, distance)) /
                        (1.0 + 0.25 * distance * distance);
        result += uEmergencyLightColor[i] * falloff * max(dot(normal, delta / max(distance, 0.1)), 0.0);
    }
    return result;
}

// A spatial field of two nearby light sources, built once from placed lamps.
// Lighting is evaluated in world space against the actual surface normal.
vec3 streetLighting(vec3 position, vec3 normal) {
    if (!uStreetLights) return vec3(0.0);
    ivec2 size = textureSize(uStreetLightMap, 0);
    int width = size.x / 2;
    ivec2 cell = ivec2(floor(position.xz / uStreetLightCell));
    if (any(lessThan(cell, ivec2(0))) || cell.x >= width || cell.y >= size.y) return vec3(0.0);
    vec3 result = vec3(0.0);
    for (int i = 0; i < 2; ++i) {
        vec4 lamp = texelFetch(uStreetLightMap, cell + ivec2(i * width, 0), 0);
        float radius = abs(lamp.w);
        if (radius < 0.1) continue;
        vec3 delta = lamp.xyz - position;
        float distance = length(delta);
        vec3 direction = delta / max(distance, 0.1);
        float falloff = (1.0 - smoothstep(radius * 0.45, radius, distance)) *
                        min(1.5, radius * radius * 0.25 / (distance * distance + radius * radius * 0.06));
        float down = smoothstep(-0.12, 0.35, direction.y);
        vec3 colour = lamp.w > 0.0 ? vec3(1.0, 0.72, 0.40) : vec3(1.0, 0.91, 0.74);
        result += colour * falloff * down * max(dot(normal, direction), 0.0);
    }
    return result * uDarkness;
}

// Share of the sun that reaches a point.
float sunlight(vec3 position, vec3 normal) {
    if (!uShadows) return 1.0;
    float slope = 1.0 - max(dot(normal, uToSun), 0.0);
    vec3 p = (uShadowMatrix * vec4(position + normal * (0.05 + 0.25 * slope), 1.0)).xyz;
    if (any(greaterThan(abs(p), vec3(1.0)))) return 1.0;
    vec2 edge = smoothstep(vec2(1.0), vec2(0.9), abs(p.xy));
    p = p * 0.5 + 0.5;
    vec2 texel = 1.0 / vec2(textureSize(uShadowMap, 0));
    // Each read blends four texels: four reads soften over about 3 x 3 of them.
    float sum = 0.0;
    for (int i = 0; i < 4; ++i)
        sum += textureLod(uShadowMap, vec3(p.xy + (vec2(i & 1, i >> 1) * 1.5 - 0.75) * texel, p.z), 0.0);
    return mix(1.0, sum / 4.0, edge.x * edge.y);
}
vec3 shade(vec3 albedo, vec3 normal, float occlusion, float sun) {
    return albedo * (uAmbient * occlusion + uSunColor * (max(dot(normal, uToSun), 0.0) * sun));
}
float fogFactor(vec3 position) {
    return uFogStrength * clamp((distance(position, uEye) - uFog.x) / uFog.y, 0.0, 1.0);
}
vec3 applyFog(vec3 color, vec3 position) {
    return mix(color, uFogColor, fogFactor(position));
}

// The weather on surfaces (OpenCiM's own, all 0 as the original).
uniform float uWet;       // of the ground, 0 to 1
uniform float uSnowCover; // 0 to 1
uniform vec4 uSeason;     // spring, autumn, bare, dry
float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float valueNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1.0, 0.0)), u.x), mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), u.x), u.y);
}
// Leaves of the game's foliage atlas are grey, coloured by the tree's
// palette. Bark and the planters occupy separate atlas regions.
bool isLeaf(vec3 texel, vec2 uv) {
    uv = fract(uv); // the original meshes use negative, repeating V coordinates
    return uv.x < 0.83 &&
           !(uv.x > 0.29 && uv.x < 0.59 && uv.y > 0.31 && uv.y < 0.54) &&
           !(uv.x > 0.59 && uv.y > 0.34 && uv.y < 0.58) &&
           texel.r - texel.b < 0.045;
}
// Snow gradually coats the ground. Broad wind drifts vary the depth, while
// a thin covering leaves the underlying material visible everywhere.
float snowOn(vec3 position, vec3 normal, float amount) {
    if (amount <= 0.0) return 0.0;
    float drift = valueNoise(position.xz * 0.09) * 0.60 + valueNoise(position.xz * 0.34) * 0.28
                + valueNoise(position.xz * 1.45) * 0.12;
    float depth = amount + (drift - 0.5) * 0.48 * sin(clamp(amount, 0.0, 1.0) * 3.14159);
    float coverage = smoothstep(0.045, 0.60, depth);
    return smoothstep(0.20, 0.80, normal.y) * coverage;
}
vec3 snowMaterial(vec3 ground, vec3 position) {
    // The snow retains the relief and a subtle trace of the texture below.
    float grains = valueNoise(position.xz * 7.5);
    float grainFade = 1.0 - smoothstep(25.0, 120.0, distance(position, uEye));
    float broad = valueNoise(position.xz * 0.38);
    float relief = dot(ground, vec3(0.299, 0.587, 0.114));
    float tone = 0.91 + 0.09 * broad + 0.075 * (grains - 0.5) * grainFade + 0.075 * (relief - 0.5);
    return vec3(0.94, 0.955, 0.98) * tone;
}
// The shallow relief of wind-packed snow and its small crystalline texture.
// Analytic gradients avoid the additional samples of finite differences.
vec2 noiseSlope(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash12(i), b = hash12(i + vec2(1.0, 0.0));
    float c = hash12(i + vec2(0.0, 1.0)), d = hash12(i + vec2(1.0, 1.0));
    return 6.0 * f * (1.0 - f) * vec2(mix(b - a, d - c, u.y), mix(c - a, d - b, u.x));
}
vec3 snowNormal(vec3 normal, vec3 position) {
    float nearDetail = 1.0 - smoothstep(25.0, 150.0, distance(position, uEye));
    vec2 slope = noiseSlope(position.xz * 0.38) * 0.10 + noiseSlope(position.xz * 4.5) * (0.085 * nearDetail);
    return normalize(normal - vec3(slope.x, 0.0, slope.y) * max(normal.y, 0.0));
}
// Wet surfaces facing up mirror the sky, more in the puddles.
vec3 wetShine(vec3 position, vec3 normal, float wet) {
    if (wet <= 0.0) return vec3(0.0);
    vec3 view = normalize(uEye - position);
    float up = smoothstep(0.75, 0.97, normal.y);
    float puddle = smoothstep(0.58, 0.72, valueNoise(position.xz * 0.23)) * smoothstep(0.4, 1.0, wet);
    float fresnel = 0.03 + 0.55 * pow(1.0 - max(dot(view, normal), 0.0), 5.0);
    float glint = pow(max(dot(reflect(-view, normal), uToSun), 0.0), 80.0);
    return (uFogColor * fresnel * (0.7 + 1.6 * puddle) + uSunColor * glint * (0.25 + 0.9 * puddle)) * wet * up;
}
vec3 wetLook(vec3 albedo, vec3 normal, float wet) {
    return albedo * (1.0 - wet * mix(0.12, 0.42, smoothstep(0.6, 0.95, normal.y)));
}
)";

constexpr const char* kObjectVertex = R"(
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec2 aUv2;
layout(location = 4) in vec4 iPositionYaw;
layout(location = 5) in vec3 iScalePitch;
layout(location = 6) in vec3 iTint;
layout(location = 7) in vec4 iOverlay;
layout(location = 8) in float iLights;
out vec3 vPosition;
out vec3 vNormal;
out vec3 vLocal;
out vec3 vLocalNormal;
out vec2 vUv;
out vec2 vUv2;
flat out vec3 vTint;
flat out vec4 vOverlay;
flat out vec3 vOrigin;
flat out float vLights;
uniform float uTime;
uniform float uSway; // trees: 1 sways them as the original's trees.shader, more in a storm
void main() {
    vTint = iTint;
    vOverlay = iOverlay;
    vOrigin = iPositionYaw.xyz;
    vLights = iLights;
    vLocal = aPosition;
    vLocalNormal = aNormal;
    float c = cos(iPositionYaw.w), s = sin(iPositionYaw.w);
    float cp = cos(iScalePitch.z), sp = sin(iScalePitch.z);
    mat3 turn = mat3(c, 0.0, -s, 0.0, 1.0, 0.0, s, 0.0, c) * mat3(1.0, 0.0, 0.0, 0.0, cp, sp, 0.0, -sp, cp);
    vec3 pos = aPosition;
    if (uSway > 0.0) {
        // metro/shaders/trees/alter.vertex: the higher, the more it moves.
        vec3 at = pos + iPositionYaw.xyz;
        float y = pos.y;
        float m = y * 0.002 * uSway * (1.0 + sin(uTime * 0.20862139 + at.z * 0.021 + at.x * 0.017));
        vec3 offset = vec3(sin(uTime * 0.69949524 + at.z * 0.17), 0.0, sin(uTime * 1.30081570 + at.x * 0.11)) * m;
        offset.y = sqrt(max(0.0, 1.0 - dot(offset, offset))) - 1.0;
        pos += offset * y;
    }
    vPosition = turn * (pos * vec3(iScalePitch.x, 1.0, iScalePitch.y)) + iPositionYaw.xyz;
    vNormal = turn * aNormal;
    vUv = aUv;
    vUv2 = aUv2;
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";

constexpr const char* kObjectFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
in vec3 vLocal;
in vec3 vLocalNormal;
in vec2 vUv;
in vec2 vUv2;
flat in vec3 vTint;
flat in vec4 vOverlay;
flat in vec3 vOrigin;
flat in float vLights;
out vec4 oColor;
uniform sampler2D uDiffuse;
uniform sampler2D uOcclusion;
uniform sampler2D uNormal;
uniform sampler2D uSpecular;
uniform sampler2D uIllumination;
uniform sampler2D uWindowMask;
uniform int uMaps; // 1: normal, 2: specular, 4: illumination
uniform bool uGlow;
uniform bool uAlphaTest;
uniform bool uTinted;
uniform bool uSwapUv;
uniform float uOpacity;
uniform vec3 uColor;
uniform bool uTree;     // the leaves follow the seasons
uniform float uSnowy;   // how much snow it takes: 1 buildings, less on ways
uniform bool uWindows;  // actual glass islands, derived from the specular map
uniform bool uRoadVehicle;
uniform bool uEmergencyVehicle;
uniform int uBeaconCount;
uniform vec4 uBeaconRects[8];
uniform vec3 uBeaconColors[8];
uniform bool uBeaconRotating;
uniform float uTime;
uniform bool uVehicleFallback;
uniform bool uCabinFallback;
uniform bool uStreetFixture;
uniform vec3 uLampAnchor;
uniform float uLampRadius;
uniform float uEmissionScale;
uniform bool uStation;
uniform vec2 uStationAxis;
uniform vec2 uStationLamp; // offset from the track and height above the platform
uniform bool uMonument;
uniform bool uAmusement;
uniform bool uEiffel;        // the Eiffel Tower, lit at night as the real one
uniform int uLandmarkLight;  // 1 floodlights, 2 golden lighting
uniform bool uLandmarkBeacon;
uniform float uSparkle;
uniform float uLandmarkTop;  // height of the model
uniform float uWindowShare;  // share of windows lit at night
uniform vec3 uVehicleMin, uVehicleMax;
bool inLens(vec2 uv, vec4 rect) {
    return all(greaterThanEqual(uv, rect.xy)) && all(lessThanEqual(uv, rect.zw));
}
float beaconSignal(vec3 source, vec3 colour) {
    if (colour.b > 0.8 && colour.r < 0.4) return source.b - max(source.r, source.g);
    if (colour.r > 0.8 && colour.g < 0.4) return source.r - max(source.g, source.b);
    if (colour.b < 0.3) return max(source.r, source.g) - source.b;
    return min(source.r, min(source.g, source.b));
}
vec3 warningLens(vec3 diffuse, vec3 emission, vec2 uv) {
    uv = fract(uv);
    for (int i = 0; i < uBeaconCount; ++i) {
        if (!inLens(uv, uBeaconRects[i])) continue;
        vec3 colour = uBeaconColors[i];
        float signal = max(beaconSignal(diffuse, colour), beaconSignal(emission, colour));
        float mask = smoothstep(0.045, 0.28, signal);
        return colour * mask;
    }
    return vec3(0.0);
}
float beaconPulse(float phase, bool rotating) {
    if (rotating) return 0.15 + 0.85 * pow(max(0.0, cos(phase * 6.283185)), 2.0);
    return 1.0 - smoothstep(0.12, 0.19, phase) + smoothstep(0.22, 0.25, phase) * (1.0 - smoothstep(0.36, 0.43, phase));
}
void main() {
    vec4 texel = texture(uDiffuse, uSwapUv ? vUv2 : vUv);
    vec4 color = texel * vec4(uColor, 1.0);
    if (uAlphaTest && color.a < 0.5) discard;
    vec2 uv = uSwapUv ? vUv2 : vUv;
    bool leaf = uTree && uTinted && isLeaf(texel.rgb, uv);
    // Winter: most leaves have fallen, the branches show.
    if (leaf && uSeason.z > 0.0 && hash12(floor(fract(uv) * 512.0)) < uSeason.z) discard;
    bool marked = vTint.r > 2.0;
    if (uTinted) color.rgb *= mix(vec3(1.0), marked ? vTint - vec3(4.0, 0.0, 0.0) : vTint, color.a);
    if (leaf) {
        float tree = hash12(vOrigin.xz);
        float turned = clamp(uSeason.y * 1.6 - tree * 0.6, 0.0, 1.0);
        vec3 autumn = mix(mix(vec3(0.98, 0.70, 0.16), vec3(0.95, 0.42, 0.10), fract(tree * 7.13)), vec3(0.75, 0.16, 0.07), step(0.8, fract(tree * 3.7)));
        color.rgb = mix(color.rgb, autumn * (0.25 + 1.2 * texel.g), turned);
        color.rgb = mix(color.rgb, color.rgb * vec3(1.02, 1.22, 0.78), uSeason.x * 0.6);
    }
    vec3 flatNormal = normalize(gl_FrontFacing ? vNormal : -vNormal);
    vec3 emission = (uMaps & 4) != 0 ? texture(uIllumination, uv).rgb : vec3(0.0);
    vec3 beacon = vec3(0.0);
    float beaconFlash = 0.0;
    if (uEmergencyVehicle && vLights >= 16.0) {
        vec3 p = (vLocal - uVehicleMin) / max(uVehicleMax - uVehicleMin, vec3(0.01));
        beacon = warningLens(texel.rgb, emission, uv);
        emission *= 1.0 - clamp(max(beacon.r, beacon.b), 0.0, 1.0);
        if (mod(floor(vLights / 8.0), 2.0) > 0.5) {
            float phase = fract(uTime * (uBeaconRotating ? 1.8 : 1.7) + step(0.5, p.x) * 0.5);
            beaconFlash = beaconPulse(phase, uBeaconRotating);
        }
    }
    float glass = 0.0;
    if (uWindows) {
        glass = texture(uWindowMask, uv).r * (1.0 - smoothstep(0.35, 0.65, abs(flatNormal.y)));
        // Some night assets include bright interior details in the diffuse
        // image itself. During daylight, subdue those lit panes as glass.
        float interior = smoothstep(0.015, 0.16, max(emission.r, max(emission.g, emission.b)));
        float luminance = dot(color.rgb, vec3(0.299, 0.587, 0.114));
        vec3 dayGlass = vec3(0.28, 0.36, 0.44) * (0.65 + 0.65 * luminance);
        color.rgb = mix(color.rgb, dayGlass, glass * interior * (1.0 - uDarkness) * 0.85);
    }
    vec3 normal = flatNormal;
    if ((uMaps & 1) != 0) {
        // The meshes have no tangents: derive them from the texture coordinates.
        vec3 px = dFdx(vPosition), py = dFdy(vPosition);
        vec2 tx = dFdx(uv), ty = dFdy(uv);
        vec3 a = cross(py, flatNormal), b = cross(flatNormal, px);
        vec3 tangent = a * tx.x + b * ty.x, bitangent = a * tx.y + b * ty.y;
        float size = max(dot(tangent, tangent), dot(bitangent, bitangent));
        if (size > 0.0) {
            vec3 n = texture(uNormal, uv).rgb * 2.0 - 1.0;
            normal = normalize(mat3(tangent * inversesqrt(size), -bitangent * inversesqrt(size), flatNormal) * vec3(n.xy, max(n.z, 0.2)));
        }
    }
    float sun = sunlight(vPosition, flatNormal);
    vec3 lit;
    if (uGlow) {
        lit = color.rgb * uDarkness;
    } else {
        float snow = snowOn(vPosition, flatNormal, uSnowCover * uSnowy);
        float wet = uWet * step(0.01, uSnowy);
        vec3 base = wetLook(color.rgb, flatNormal, wet);
        color.rgb = snow > 0.0 ? mix(base, snowMaterial(color.rgb, vPosition), snow) : base;
        vec3 surfaceNormal = snow > 0.0 ? normalize(mix(normal, snowNormal(flatNormal, vPosition), snow)) : normal;
        lit = shade(color.rgb, surfaceNormal, texture(uOcclusion, uSwapUv ? vUv : vUv2).r, sun);
        lit += color.rgb * streetLighting(vPosition, normal);
        lit += (color.rgb * 0.8 + vec3(0.12)) * emergencyLighting(vPosition, flatNormal);
        if ((uMaps & 2) != 0) {
            vec3 halfway = normalize(uToSun + normalize(uEye - vPosition));
            lit += texture(uSpecular, uv).rgb * uSunColor * (pow(max(dot(normal, halfway), 0.0), 40.0) * sun * 0.6) * (1.0 - snow);
        }
        lit += wetShine(vPosition, flatNormal, wet) * (1.0 - snow);
        lit += emission * uEmissionScale * (uRoadVehicle ? step(0.5, vLights) : 1.0);
        lit += beacon * beaconFlash * 2.8;
        if (uWindows && (uMaps & 4) == 0 && uDarkness > 0.0 && glass > 0.0) {
            // Group nearby panes into rooms using the facade's coordinates.
            vec3 wall = abs(vLocalNormal.x) > abs(vLocalNormal.z) ? vLocal.zyx : vLocal.xyz;
            vec2 room = floor(vec2(wall.x / 2.8, wall.y / 3.2));
            float choice = hash12(floor(vOrigin.xz * 0.37) + room * vec2(17.13, 31.7) + vec2(wall.z > 0.0 ? 11.0 : 0.0));
            float lit_ = step(choice, uWindowShare);
            vec3 lamp = mix(vec3(1.0, 0.65, 0.29), vec3(0.94, 0.91, 0.77), hash12(room + 2.7));
            // Retain the texture's frame and shading instead of painting solid squares.
            float detail = 0.72 + 0.85 * dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            lit += lamp * glass * lit_ * uDarkness * detail;
        }
        if (uVehicleFallback && vLights > 0.0) {
            // For cars with no native illumination map, light only plausible
            // lens texels on the actual front/rear geometry. No floating halos.
            vec3 p = (vLocal - uVehicleMin) / max(uVehicleMax - uVehicleMin, vec3(0.01));
            float side = smoothstep(0.22, 0.34, abs(p.x - 0.5));
            float low = smoothstep(0.10, 0.22, p.y) * (1.0 - smoothstep(0.52, 0.71, p.y));
            float front = (1.0 - smoothstep(0.04, 0.20, p.z)) * smoothstep(0.12, 0.65, -vLocalNormal.z);
            float rear = smoothstep(0.80, 0.96, p.z) * smoothstep(0.12, 0.65, vLocalNormal.z);
            vec3 spec = texture(uSpecular, uv).rgb;
            float whiteLens = smoothstep(0.32, 0.67, min(texel.r, min(texel.g, texel.b))) * smoothstep(0.28, 0.60, max(spec.r, max(spec.g, spec.b)));
            float redLens = smoothstep(0.12, 0.32, texel.r - max(texel.g, texel.b)) * smoothstep(0.25, 0.55, texel.r);
            float frontOn = mod(vLights, 2.0), rearOn = mod(floor(vLights * 0.5), 2.0);
            lit += uDarkness * low * side * (vec3(0.95, 0.85, 0.63) * whiteLens * front * frontOn + vec3(0.80, 0.035, 0.015) * redLens * rear * rearOn);
        }
        if (uCabinFallback && vLights > 0.0) {
            // The native specular maps distinguish window glass from the
            // painted sides on the public transport models, including DLCs.
            vec3 p = (vLocal - uVehicleMin) / max(uVehicleMax - uVehicleMin, vec3(0.01));
            vec3 spec = texture(uSpecular, uv).rgb;
            float sides = smoothstep(0.25, 0.65, abs(vLocalNormal.x));
            float passengerArea = smoothstep(0.08, 0.20, p.z) * (1.0 - smoothstep(0.88, 0.98, p.z));
            float glass = smoothstep(0.58, 0.84, min(spec.r, min(spec.g, spec.b))) *
                          smoothstep(0.32, 0.50, p.y) * sides * passengerArea *
                          (1.0 - smoothstep(0.25, 0.65, abs(vLocalNormal.y)));
            // Passenger compartments are illuminated, while the driver's
            // windscreen stays dark to preserve visibility of the road.
            lit += vec3(0.88, 0.77, 0.56) * glass * uDarkness * (0.22 + 0.80 * dot(texel.rgb, vec3(0.299, 0.587, 0.114)));
        }
        if (uStation && uDarkness > 0.0) {
            float material = dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            // Pools of light repeat along the platforms, with the lamps
            // overhead and on either side of the track. Keep roofs subdued.
            float along = dot(vLocal.xz, uStationAxis);
            float across = dot(vLocal.xz, vec2(-uStationAxis.y, uStationAxis.x));
            float lateral = abs(abs(across) - uStationLamp.x);
            float span = abs(fract(along / 12.0 + 0.5) - 0.5) * 12.0;
            float vertical = vLocal.y - uStationLamp.y;
            float pool = 1.0 - smoothstep(2.0, 9.5, length(vec3(span, lateral, vertical)));
            float belowLamp = 1.0 - smoothstep(-0.15, 1.0, vertical);
            float lighting = 0.20 + (0.25 + 2.0 * pool) * belowLamp;
            lit += vec3(1.0, 0.88, 0.66) * material * lighting * uDarkness;
        }
        if (uMonument && uDarkness > 0.0 && vLocal.y > 0.4) {
            float material = dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            float facade = 1.0 - 0.75 * abs(vLocalNormal.y);
            float uplight = 0.35 + 0.65 * exp(-max(vLocal.y, 0.0) * 0.045);
            lit += vec3(1.0, 0.82, 0.58) * material * facade * uplight * uDarkness * 1.25;
        }
        if (uEiffel && uDarkness > 0.0 && vLocal.y > 2.5) { // the ground of its square stays dark
            float h = clamp(vLocal.y / max(uLandmarkTop, 1.0), 0.0, 1.0);
            float luminance = dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            vec3 cell = floor(vLocal / vec3(5.0, 7.0, 5.0));
            vec3 offset = fract(vLocal / vec3(5.0, 7.0, 5.0)) - 0.5;
            float fixture = 1.0 - smoothstep(0.06, 0.19, length(offset));
            float pool = (1.0 - smoothstep(0.12, 0.80, length(offset))) * (0.35 + 0.65 * abs(vLocalNormal.y));
            float platforms = exp(-abs(h - 0.28) * 75.0) + exp(-abs(h - 0.56) * 85.0);
            float strength = uLandmarkLight == 2 ? 1.0 : 0.55;
            lit += vec3(1.0, 0.66, 0.24) * (0.18 + luminance) * (pool * 1.4 + platforms * 0.65) * strength * uDarkness;
            lit += vec3(1.0, 0.78, 0.42) * fixture * 2.5 * uDarkness;
            if (uSparkle > 0.0) {
                float seed = hash12(cell.xz + vec2(cell.y * 17.31, cell.y * 3.7));
                float flash = hash12(vec2(seed * 91.7, floor(uTime * 8.0 + seed * 8.0)));
                lit += vec3(1.0, 0.98, 0.92) * fixture * step(0.84, flash) * 5.0 * uSparkle * uDarkness;
            }
            if (uLandmarkBeacon && h > 0.955) {
                // The beacon's four beams turn once a minute: bright when one faces the eye.
                vec2 toEye = normalize((uEye - vPosition).xz);
                float angle = atan(toEye.y, toEye.x) - uTime * 6.283185 / 60.0;
                float facing = pow(max(0.0, cos(angle * 4.0)), 24.0);
                lit += vec3(1.0, 0.96, 0.85) * (0.6 + 9.0 * facing) * uDarkness;
            }
        }
        if (uAmusement && uDarkness > 0.0) {
            vec3 bulbCell = floor(vLocal * 2.0);
            vec3 bulbOffset = fract(vLocal * 2.0) - 0.5;
            float bulb = (1.0 - smoothstep(0.10, 0.26, length(bulbOffset))) * step(0.72, hash12(bulbCell.xz + bulbCell.y * 19.0));
            vec3 hue = mix(vec3(1.0, 0.68, 0.24), vec3(0.5, 0.75, 1.0), step(0.65, hash12(bulbCell.xz + 5.0)));
            lit += hue * bulb * 2.0 * uDarkness;
        }
        if (uStreetFixture) {
            // Light up the lantern itself at the bulb, not the whole pole.
            float nearBulb = 1.0 - smoothstep(0.22, 0.65, length(vLocal - uLampAnchor));
            vec3 lamp = uLampRadius > 0.0 ? vec3(1.0, 0.72, 0.40) : vec3(1.0, 0.91, 0.74);
            lit += lamp * nearBulb * uDarkness * (0.55 + 0.85 * max(texel.r, max(texel.g, texel.b)));
        }
    }
    if (marked) lit = mix(lit, vec3(1.0, 0.12, 0.05) * (0.35 + dot(lit, vec3(0.5))), 0.6);
    lit = mix(lit, vOverlay.rgb, vOverlay.a); // a data mode's colour (FUN_100ec350)
    oColor = vec4(uGlow ? lit : applyFog(lit, vPosition), color.a * uOpacity);
}
)";

constexpr const char* kShadowFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
in vec2 vUv;
in vec2 vUv2;
flat in vec3 vTint;
uniform sampler2D uDiffuse;
uniform bool uAlphaTest;
uniform bool uSwapUv;
uniform bool uTree;
uniform bool uTinted;
void main() {
    vec2 uv = uSwapUv ? vUv2 : vUv;
    vec4 texel = texture(uDiffuse, uv);
    if (uAlphaTest && texel.a < 0.5) discard;
    // As the object shader: bare trees cast thinner shadows.
    if (uTree && uTinted && uSeason.z > 0.0 && isLeaf(texel.rgb, uv) &&
        hash12(floor(fract(uv) * 512.0)) < uSeason.z) discard;
}
)";

constexpr const char* kTerrainVertex = R"(
layout(location = 0) in vec2 aCell;
uniform isampler2D uHeight;
uniform vec2 uChunk;
uniform float uCellSize;
uniform float uDrop;
out vec3 vPosition;
out vec3 vNormal;
out vec3 vStreetLight;
float heightAt(ivec2 c) {
    return float(texelFetch(uHeight, clamp(c, ivec2(0), textureSize(uHeight, 0) - 1), 0).r) * (3.0 / 256.0);
}
void main() {
    ivec2 c = min(ivec2(uChunk + aCell), textureSize(uHeight, 0));
    vPosition = vec3(float(c.x) * uCellSize, heightAt(c) - uDrop, float(c.y) * uCellSize);
    vNormal = vec3(heightAt(c - ivec2(1, 0)) - heightAt(c + ivec2(1, 0)), 2.0 * uCellSize,
                   heightAt(c - ivec2(0, 1)) - heightAt(c + ivec2(0, 1)));
    vStreetLight = streetLighting(vPosition, normalize(vNormal));
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";

constexpr const char* kTerrainFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
in vec3 vStreetLight;
out vec4 oColor;
uniform usampler2D uAttributes; // r: cell attributes, g: paved triangles
uniform sampler2D uGround[14];
uniform float uCellSize;
uniform bool uLower;
uniform bool uUnderground;

float wear(ivec2 c) {
    uint a = texelFetch(uAttributes, clamp(c, ivec2(0), textureSize(uAttributes, 0) - 1), 0).r;
    return (a & 0x28u) == 0u ? float(a & 7u) / 7.0 : 0.0;
}
bool hardGround(ivec2 c) {
    uvec2 info = texelFetch(uAttributes, clamp(c, ivec2(0), textureSize(uAttributes, 0) - 1), 0).rg;
    return (info.r & 0x08u) != 0u || (info.g & 0x0fu) != 0u;
}
float snowBank(ivec2 cell, vec2 withinCell) {
    // Snow pushed off walkways gathers on the side nearest exposed ground.
    vec2 lo = 1.0 - smoothstep(vec2(0.0), vec2(0.65), withinCell);
    vec2 hi = smoothstep(vec2(0.35), vec2(1.0), withinCell);
    return max(max(hardGround(cell + ivec2(-1, 0)) ? 0.0 : lo.x,
                   hardGround(cell + ivec2(1, 0)) ? 0.0 : hi.x),
               max(hardGround(cell + ivec2(0, -1)) ? 0.0 : lo.y,
                   hardGround(cell + ivec2(0, 1)) ? 0.0 : hi.y));
}
vec3 yard(uint kind, vec2 uv) {
    switch (kind) {
    case 0u: return texture(uGround[6], uv).rgb;
    case 1u: return texture(uGround[7], uv).rgb;
    case 2u: return texture(uGround[8], uv).rgb;
    case 3u: return texture(uGround[9], uv).rgb;
    case 4u: return texture(uGround[10], uv).rgb;
    case 5u: return texture(uGround[11], uv).rgb;
    case 6u: return texture(uGround[12], uv).rgb;
    }
    return texture(uGround[13], uv).rgb;
}
void main() {
    vec2 grid = vPosition.xz / uCellSize;
    ivec2 cell = min(ivec2(grid), textureSize(uAttributes, 0) - 1);
    uvec2 info = texelFetch(uAttributes, cell, 0).rg;
    uint attributes = info.r;
    if (uUnderground && (info.g & 0x100u) != 0u) discard;

    // Which of the cell's four triangles is this? 0: -z, 1: +x, 2: +z, 3: -x.
    vec2 f = fract(grid) - 0.5;
    int quarter = abs(f.x) > abs(f.y) ? (f.x > 0.0 ? 1 : 3) : (f.y > 0.0 ? 2 : 0);
    bool covered = ((attributes >> (8 + quarter)) & 1u) != 0u;
    bool paved = ((info.g >> quarter) & 1u) != 0u;
    // Covered ground sinks slightly, so that roads can show their own surface.
    if (uLower != (covered && !paved)) discard;

    vec3 normal = normalize(vNormal);
    vec2 uv = vPosition.xz / 24.0;
    vec3 color;
    if ((attributes & 0x20u) != 0u) {
        uint kind = attributes & 3u;
        vec2 fieldUv = (kind & 1u) != 0u ? uv.yx : uv;
        color = kind < 2u ? texture(uGround[4], fieldUv).rgb : texture(uGround[5], fieldUv).rgb;
    } else if ((attributes & 0x08u) != 0u) {
        color = yard(attributes & 7u, vPosition.xz / 6.0);
    } else {
        vec2 p = grid - 0.5;
        ivec2 c = ivec2(floor(p));
        vec2 w = fract(p);
        float worn = mix(mix(wear(c), wear(c + ivec2(1, 0)), w.x), mix(wear(c + ivec2(0, 1)), wear(c + ivec2(1, 1)), w.x), w.y);
        color = mix(texture(uGround[0], uv).rgb, texture(uGround[1], uv).rgb, worn);
        color = mix(color, texture(uGround[2], uv).rgb, clamp(-vPosition.y - 3.0, 0.0, 1.0));
    }
    if ((attributes & 0x28u) == 0u && !covered) {
        // The grass through the year: fresh in spring, straw when dry or in winter.
        float grass = 1.0 - clamp(-vPosition.y - 3.0, 0.0, 1.0);
        vec3 straw = vec3(dot(color, vec3(0.45, 0.45, 0.1))) * vec3(1.25, 1.05, 0.62);
        color = mix(color, straw, grass * max(uSeason.w, uSeason.y * 0.35) * 0.75);
        color = mix(color, color * vec3(1.0, 1.12, 0.85), grass * uSeason.x * 0.5);
        color = mix(color, texture(uGround[3], uv).rgb, smoothstep(0.75, 0.55, normal.y));
    }
    float snow = 0.0;
    if (!uUnderground && uSnowCover > 0.0) {
        float retention = 1.15;
        if (covered && !paved) retention = 0.35;
        else if (paved || (attributes & 0x08u) != 0u)
            retention = 0.58 + 0.45 * snowBank(cell, fract(grid));
        snow = snowOn(vPosition, normal, uSnowCover * retention);
    }
    float wet = uUnderground ? 0.0 : uWet;
    vec3 base = wetLook(color, normal, wet);
    color = snow > 0.0 ? mix(base, snowMaterial(color, vPosition), snow) : base;
    vec3 surfaceNormal = snow > 0.0 ? normalize(mix(normal, snowNormal(normal, vPosition), snow)) : normal;
    vec3 lit = shade(color, surfaceNormal, 1.0, sunlight(vPosition, normal)) + color * vStreetLight + wetShine(vPosition, normal, wet) * (1.0 - snow);
    lit += (color * 0.8 + vec3(0.12)) * emergencyLighting(vPosition, normal);
    oColor = vec4(applyFog(lit, vPosition), 1.0);
}
)";

constexpr const char* kWaterVertex = R"(
uniform vec2 uSize;
uniform float uLevel;
out vec3 vPosition;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vPosition = vec3(corner.x * uSize.x, uLevel, corner.y * uSize.y);
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";

constexpr const char* kWaterFragment = R"(
in vec3 vPosition;
out vec4 oColor;
uniform sampler2D uWaves;
uniform float uTime;
uniform usampler2D uAttributes;
uniform float uCellSize;
uniform bool uUnderground;
void main() {
    if (uUnderground) {
        ivec2 cell = clamp(ivec2(vPosition.xz / uCellSize), ivec2(0), textureSize(uAttributes, 0) - 1);
        if ((texelFetch(uAttributes, cell, 0).g & 0x100u) != 0u) discard;
    }
    vec2 uv = vPosition.xz / 24.0;
    vec3 a = texture(uWaves, uv + vec2(0.013, 0.007) * uTime).xyz * 2.0 - 1.0;
    vec3 b = texture(uWaves, uv * 0.61 - vec2(0.009, 0.011) * uTime).xyz * 2.0 - 1.0;
    vec3 normal = normalize(vec3(a.x + b.x, 6.0, a.y + b.y));
    vec3 view = normalize(uEye - vPosition);
    float fresnel = 0.05 + 0.6 * pow(1.0 - max(dot(view, normal), 0.0), 4.0);
    float glint = pow(max(dot(reflect(-uToSun, normal), view), 0.0), 128.0);
    vec3 color = mix(vec3(0.12, 0.20, 0.23) * (uAmbient + 0.15), uFogColor, fresnel) + uSunColor * glint * 0.35;
    oColor = vec4(applyFog(color, vPosition), 0.86);
}
)";

// The earth around tunnels: the engine's earthMaterial (engine.script), a floor
// at -0x800 height units and walls up to the ground (GSystem.dll, FUN_100d6ab0).
constexpr const char* kEarthVertex = R"(
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
out vec3 vPosition;
out vec3 vNormal;
void main() {
    vPosition = aPosition;
    vNormal = aNormal;
    gl_Position = uViewProjection * vec4(aPosition, 1.0);
}
)";

constexpr const char* kEarthFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
out vec4 oColor;
uniform sampler2D uEarth;
void main() {
    vec3 normal = normalize(vNormal);
    vec2 uv = abs(normal.y) > 0.5 ? vPosition.xz / 12.0 : vec2(vPosition.x + vPosition.z, vPosition.y) / 12.0;
    oColor = vec4(applyFog(shade(texture(uEarth, uv).rgb, normal, 1.0, 1.0), vPosition), 1.0);
}
)";

// OpenCiM's sky, drawn behind the city when the Remastered settings ask for
// it: blue overhead, the fog colour at the horizon (so that distant ground
// melts into it), the sun, clouds that drift with the wind, stars at night.
constexpr const char* kSkyVertex = R"(
out vec2 vNdc;
void main() {
    vNdc = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    gl_Position = vec4(vNdc, 1.0, 1.0);
}
)";

constexpr const char* kSkyFragment = R"(
in vec2 vNdc;
out vec4 oColor;
uniform vec3 uForward, uRight, uUp;
uniform vec2 uTan;
uniform vec3 uZenith;
uniform float uClouds, uRain, uMist, uFlash, uTime, uWind;
float fbm(vec2 p) {
    float sum = 0.0, amp = 0.5;
    for (int i = 0; i < 5; ++i) {
        sum += valueNoise(p) * amp;
        p = p * 2.03 + vec2(17.1, 9.2);
        amp *= 0.5;
    }
    return sum;
}
void main() {
    vec3 dir = normalize(uForward + uRight * vNdc.x * uTan.x + uUp * vNdc.y * uTan.y);
    float h = dir.y;
    vec3 sky = mix(uFogColor, uZenith, pow(smoothstep(-0.02, 0.6, h), 0.7));
    if (h < 0.0) sky = uFogColor * (1.0 - 0.08 * smoothstep(0.0, -0.3, h));
    float sunUp = smoothstep(-0.12, 0.05, uToSun.y);
    float clear = 1.0 - smoothstep(0.3, 0.95, uClouds);
    float toSun = max(dot(dir, uToSun), 0.0);
    float twilight = (1.0 - smoothstep(0.04, 0.32, abs(uToSun.y))) * (1.0 - smoothstep(0.75, 1.0, uDarkness));
    float horizon = exp(-max(h, 0.0) * 5.0);
    float sunward = pow(toSun, 3.0);
    sky += vec3(0.65, 0.25, 0.12) * twilight * horizon * (0.25 + 0.75 * sunward) * clear;
    sky += uSunColor * (pow(toSun, 1200.0) * 4.0 + pow(toSun, 14.0) * 0.12) * sunUp * clear;
    if (h > 0.0) {
        // Stars, where the night is clear.
        vec2 cell = floor(dir.xz / (h + 0.25) * 420.0);
        float star = step(0.9965, hash12(cell)) * hash12(cell + 7.0);
        sky += vec3(star) * smoothstep(0.55, 0.95, uDarkness) * clear * smoothstep(0.0, 0.2, h);
        // Clouds on a layer high above, moving with the wind.
        vec2 p = dir.xz / (h + 0.08) * 1.6 + vec2(0.012, 0.007) * uTime * uWind;
        float n = fbm(p);
        float cover = smoothstep(1.02 - uClouds * 0.95, 1.25 - uClouds * 0.8, n + 0.25);
        float thick = smoothstep(0.3, 0.9, n + uClouds * 0.3);
        vec3 lit = uAmbient * 0.95 + uSunColor * 0.42 * (1.0 - 0.6 * thick);
        vec3 cloud = mix(lit, lit * 0.55, thick * (0.4 + 0.6 * uRain));
        cloud += vec3(0.9, 0.92, 1.0) * uFlash * 1.5 * (0.6 + 0.4 * thick);
        sky = mix(sky, cloud, cover * smoothstep(0.0, 0.1, h));
    }
    sky = mix(sky, uFogColor, uMist * 0.85);
    oColor = vec4(sky, 1.0);
}
)";

// Rain and snow: drops in a box that follows the camera. Each has a place
// of its own in the world, which falls and comes round at the bottom.
constexpr const char* kFallVertex = R"(
layout(location = 0) in vec2 aCorner; // across -1..1, along 0..1
layout(location = 1) in vec4 iSeed;
uniform vec3 uBoxOrigin;
uniform float uBox;
uniform vec3 uVelocity;
uniform float uTime;
uniform vec2 uSize; // length, width
uniform bool uSnow;
uniform vec3 uRight, uUp;
out vec2 vCorner;
out vec3 vPosition;
out float vFade;
void main() {
    vec3 p = iSeed.xyz * uBox + uVelocity * uTime * (0.85 + 0.3 * iSeed.w);
    if (uSnow) p += vec3(sin(uTime * 0.9 + iSeed.w * 40.0), 0.0, cos(uTime * 0.7 + iSeed.w * 31.0)) * 0.35;
    vec3 inBox = mod(p - uBoxOrigin, uBox);
    vec3 world = uBoxOrigin + inBox;
    vec3 edge = min(inBox, vec3(uBox) - inBox) / (uBox * 0.12);
    vFade = clamp(min(min(edge.x, edge.y), edge.z), 0.0, 1.0);
    vCorner = aCorner;
    vec3 position;
    if (uSnow) {
        // Keep the flake's world size independent of the camera's zoom.
        // Limit the apparent size of nearby flakes and soften distant,
        // subpixel flakes so they remain visible without becoming white discs.
        float depth = max(1.0, dot(world - uEye, cross(uUp, uRight)));
        float radius = uSize.y * (0.55 + 0.9 * iSeed.w);
        float apparent = clamp(radius, depth * 0.00045, depth * 0.0011);
        vFade *= smoothstep(2.0, 12.0, depth) * min(1.0, sqrt(radius / apparent));
        position = world + (uRight * aCorner.x + uUp * (aCorner.y * 2.0 - 1.0)) * apparent;
    } else {
        vec3 along = normalize(uVelocity);
        vec3 side = normalize(cross(along, world - uEye));
        position = world + side * aCorner.x * uSize.y + along * (aCorner.y - 0.5) * uSize.x;
    }
    vPosition = position;
    gl_Position = uViewProjection * vec4(position, 1.0);
}
)";

constexpr const char* kFallFragment = R"(
in vec2 vCorner;
in vec3 vPosition;
in float vFade;
out vec4 oColor;
uniform bool uSnow;
uniform float uOpacity;
void main() {
    float a;
    vec3 color;
    if (uSnow) {
        a = 1.0 - smoothstep(0.45, 1.0, length(vec2(vCorner.x, vCorner.y * 2.0 - 1.0)));
        color = vec3(0.92, 0.96, 1.0) * (uAmbient * 0.8 + uSunColor * 0.45 + vec3(0.12));
    } else {
        a = (1.0 - vCorner.x * vCorner.x) * smoothstep(0.0, 0.35, vCorner.y) * smoothstep(1.0, 0.7, vCorner.y);
        color = uAmbient * 1.1 + uSunColor * 0.25 + vec3(0.06);
    }
    float fog = fogFactor(vPosition);
    oColor = vec4(mix(color, uFogColor, fog), a * vFade * uOpacity * (1.0 - fog * 0.8));
}
)";



GLuint mapTexture(GLint internalFormat, GLenum format, GLenum type, std::uint32_t w, std::uint32_t h, const void* data) {
    GLuint id;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, format, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return id;
}

void bindTexture(int unit, GLuint id) {
    gl::ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    glBindTexture(GL_TEXTURE_2D, id);
}

constexpr const char* kLightSuffix = "#light"; // of the lighter meshes in meshes_
constexpr int kShadowUnit = 15; // last one that every fragment shader may use
constexpr int kStreetLightUnit = 17; // terrain uses it only in the vertex stage
/// Where the original engine goes over to its lighter meshes and stops drawing
/// GRID_ITEM_HIDE_LOD items (GSystem.dll, FUN_100d6ab0 and FUN_100eb5a0).
constexpr float kLightDistance = 300;
/// Extra width of the shadow map, so that it stays good while the camera
/// moves: $shadows.safeMargin in the game's engine.script.
constexpr float kShadowMargin = 1.4f;
/// Places of drops of rain or snowflakes, for the heaviest fall.
constexpr int kFallDrops = 14000;

const void* bufferOffset(std::size_t n) { return reinterpret_cast<const void*>(n); }

} // namespace

CityRenderer::CityRenderer(const Vfs& vfs, TextureCache& textures)
    : vfs_(vfs), textures_(textures), objectShader_(kCommon, kObjectVertex, kObjectFragment),
      terrainShader_(kCommon, kTerrainVertex, kTerrainFragment), waterShader_(kCommon, kWaterVertex, kWaterFragment), shadowShader_(kCommon, kObjectVertex, kShadowFragment),
      earthShader_(kCommon, kEarthVertex, kEarthFragment), skyShader_(kCommon, kSkyVertex, kSkyFragment), fallShader_(kCommon, kFallVertex, kFallFragment) {
    gl::GenBuffers(1, &instanceBuffer_);
    gl::GenVertexArrays(1, &emptyVao_);

    // What falls: one quad, drawn once for each place of a drop.
    {
        const float quad[] = {-1, 0, 1, 0, -1, 1, 1, 1};
        std::vector<float> seeds;
        Random random(20261218);
        for (int i = 0; i < kFallDrops * 4; ++i) seeds.push_back(random.unit());
        gl::GenVertexArrays(1, &fallVao_);
        gl::BindVertexArray(fallVao_);
        GLuint corners = 0;
        gl::GenBuffers(1, &corners);
        gl::BindBuffer(GL_ARRAY_BUFFER, corners);
        gl::BufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
        gl::EnableVertexAttribArray(0);
        gl::VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        gl::GenBuffers(1, &fallBuffer_);
        gl::BindBuffer(GL_ARRAY_BUFFER, fallBuffer_);
        gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(seeds.size() * sizeof(float)), seeds.data(), GL_STATIC_DRAW);
        gl::EnableVertexAttribArray(1);
        gl::VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
        gl::VertexAttribDivisor(1, 1);
        // The quad's buffer stays with the vertex array (deleted with it in effect: never freed before exit).
        gl::BindVertexArray(0);
    }

    // One grid patch shared by every chunk, with three levels of detail.
    constexpr std::uint32_t n = kChunkCells + 1;
    std::vector<float> vertices;
    for (std::uint32_t z = 0; z < n; ++z)
        for (std::uint32_t x = 0; x < n; ++x) {
            vertices.push_back(static_cast<float>(x));
            vertices.push_back(static_cast<float>(z));
        }
    std::vector<std::uint16_t> indices;
    for (std::size_t lod = 0; lod < terrainLods_.size(); ++lod) {
        const std::uint32_t step = 1u << lod;
        terrainLods_[lod].offset = static_cast<GLsizei>(indices.size());
        for (std::uint32_t z = 0; z < kChunkCells; z += step)
            for (std::uint32_t x = 0; x < kChunkCells; x += step) {
                const std::uint32_t a = z * n + x, b = a + step, c = a + step * n, d = c + step;
                for (const std::uint32_t i : {a, c, b, b, c, d}) indices.push_back(static_cast<std::uint16_t>(i));
            }
        terrainLods_[lod].count = static_cast<GLsizei>(indices.size()) - terrainLods_[lod].offset;
    }
    gl::GenVertexArrays(1, &terrainVao_);
    gl::BindVertexArray(terrainVao_);
    gl::GenBuffers(1, &terrainVertices_);
    gl::BindBuffer(GL_ARRAY_BUFFER, terrainVertices_);
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(float)), vertices.data(), GL_STATIC_DRAW);
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    gl::GenBuffers(1, &terrainIndices_);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, terrainIndices_);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * 2), indices.data(), GL_STATIC_DRAW);
    gl::BindVertexArray(0);
}

CityRenderer::~CityRenderer() {
    clear();
    gl::DeleteBuffers(1, &instanceBuffer_);
    gl::DeleteBuffers(1, &fallBuffer_);
    gl::DeleteVertexArrays(1, &fallVao_);
    gl::DeleteVertexArrays(1, &emptyVao_);
    gl::DeleteBuffers(1, &terrainVertices_);
    gl::DeleteBuffers(1, &terrainIndices_);
    gl::DeleteVertexArrays(1, &terrainVao_);
    resizeShadows(0);
    deleteTarget();
    if (snapTarget_) gl::DeleteFramebuffers(1, &snapTarget_);
    if (snapTexture_) glDeleteTextures(1, &snapTexture_);
    if (snapDepth_) gl::DeleteRenderbuffers(1, &snapDepth_);
    if (shotTarget_) gl::DeleteFramebuffers(1, &shotTarget_);
    if (shotTexture_) glDeleteTextures(1, &shotTexture_);
    if (shotDepth_) gl::DeleteRenderbuffers(1, &shotDepth_);
}

void CityRenderer::resizeShadows(int size) {
    shadowSize_ = size;
    shadowsValid_ = false;
    for (ShadowMap* m : {&mapShadows_, &liveShadows_}) {
        if (m->target) gl::DeleteFramebuffers(1, &m->target);
        if (m->texture) glDeleteTextures(1, &m->texture);
        *m = {};
    }
    if (size <= 0) return;
    bool complete = true;
    for (ShadowMap* m : {&mapShadows_, &liveShadows_}) {
        glGenTextures(1, &m->texture);
        glBindTexture(GL_TEXTURE_2D, m->texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        gl::GenFramebuffers(1, &m->target);
        gl::BindFramebuffer(GL_FRAMEBUFFER, m->target);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m->texture, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        complete = complete && gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (complete) return;
    log::warning("shadows are not available on this graphics driver");
    resizeShadows(0);
    shadowSize_ = size; // do not try again at each frame
}

void CityRenderer::deleteTarget() {
    if (target_) gl::DeleteFramebuffers(1, &target_);
    if (resolved_) gl::DeleteFramebuffers(1, &resolved_);
    gl::DeleteRenderbuffers(static_cast<GLsizei>(targetBuffers_.size()), targetBuffers_.data()); // zeros are ignored
    target_ = resolved_ = 0;
    targetBuffers_ = {};
}

void CityRenderer::resizeTarget(int width, int height, int samples) {
    GLint most = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &most);
    samples = samples > 1 ? std::min(samples, most) : 0;
    if (width == targetWidth_ && height == targetHeight_ && samples == targetSamples_) return;
    targetWidth_ = width;
    targetHeight_ = height;
    targetSamples_ = samples;
    deleteTarget();
    gl::GenRenderbuffers(static_cast<GLsizei>(targetBuffers_.size()), targetBuffers_.data());
    const auto attach = [&](GLuint buffer, GLenum point, GLenum format, int count) {
        gl::BindRenderbuffer(GL_RENDERBUFFER, buffer);
        gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, count, format, width, height);
        gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, point, GL_RENDERBUFFER, buffer);
    };
    gl::GenFramebuffers(1, &target_);
    gl::BindFramebuffer(GL_FRAMEBUFFER, target_);
    attach(targetBuffers_[0], GL_COLOR_ATTACHMENT0, GL_RGBA8, samples);
    attach(targetBuffers_[1], GL_DEPTH_ATTACHMENT, GL_DEPTH_COMPONENT24, samples);
    bool complete = gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (samples) {
        gl::GenFramebuffers(1, &resolved_);
        gl::BindFramebuffer(GL_FRAMEBUFFER, resolved_);
        attach(targetBuffers_[2], GL_COLOR_ATTACHMENT0, GL_RGBA8, 0);
        complete = complete && gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (complete) return;
    log::warning("the city is drawn straight to the window: no antialiasing or reduced resolution on this graphics driver");
    deleteTarget();
}

void CityRenderer::clear() {
    for (auto& [path, m] : meshes_) {
        gl::DeleteBuffers(1, &m.vertices);
        gl::DeleteBuffers(1, &m.indices);
        gl::DeleteVertexArrays(1, &m.vao);
    }
    meshes_.clear();
    batches_.clear();
    looseBatch_.clear();
    agentBatch_.clear();
    chunks_.clear();
    shadowsValid_ = false;
    heights_.clear();
    attributes_.clear();
    dug_.clear();
    earthCount_ = 0;
    gl::DeleteBuffers(1, &earthVertices_);
    gl::DeleteVertexArrays(1, &earthVao_);
    earthVertices_ = earthVao_ = 0;
    for (GLuint* t : {&heightTexture_, &attributeTexture_}) {
        if (*t) glDeleteTextures(1, t);
        *t = 0;
    }
    if (streetLightTexture_) glDeleteTextures(1, &streetLightTexture_);
    streetLightTexture_ = 0;
    streetLightsDirty_ = true;
    streetAgentPositions_.clear();
}

const CityRenderer::GpuMesh* CityRenderer::loadMesh(const std::string& path) {
    if (const auto it = meshes_.find(path); it != meshes_.end()) return it->second.radius > 0 ? &it->second : nullptr;
    GpuMesh& g = meshes_[path]; // left empty on failure, so that it is reported once
    ObjectMesh o;
    try {
        o = ObjectMesh::parse(vfs_.read(path));
    } catch (const std::exception& e) {
        log::warning("mesh " + path + ": " + e.what());
        return nullptr;
    }
    if (o.mesh.indices.empty()) return nullptr;
    upload(g, o, o.mesh, o.mesh.vertices);
    if (!o.secondary.indices.empty()) upload(meshes_[path + kLightSuffix], o, o.secondary, o.secondary.vertices);
    return &g; // stays in place when meshes_ grows
}

void CityRenderer::upload(GpuMesh& g, const ObjectMesh& o, const Mesh& mesh, const std::vector<Vertex>& vertices) {
    g.subMeshes = mesh.subMeshes;
    g.hasUv2 = mesh.hasUv2;
    g.center = (o.boundsMin + o.boundsMax) * 0.5f;
    g.boundsMin = o.boundsMin;
    g.boundsMax = o.boundsMax;
    g.radius = std::max(length(o.boundsMax - o.boundsMin) * 0.5f, 0.01f);
    g.triangles = mesh.indices.size() / 3;

    gl::GenVertexArrays(1, &g.vao);
    gl::BindVertexArray(g.vao);
    gl::GenBuffers(1, &g.vertices);
    gl::BindBuffer(GL_ARRAY_BUFFER, g.vertices);
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
    const auto attribute = [](GLuint index, GLint size, std::size_t offset) {
        gl::EnableVertexAttribArray(index);
        gl::VertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(Vertex), bufferOffset(offset));
    };
    attribute(0, 3, offsetof(Vertex, position));
    attribute(1, 3, offsetof(Vertex, normal));
    attribute(2, 2, offsetof(Vertex, uv));
    attribute(3, 2, offsetof(Vertex, uv2));
    gl::GenBuffers(1, &g.indices);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.indices);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * 4), mesh.indices.data(), GL_STATIC_DRAW);
    for (const GLuint index : {4u, 5u, 6u, 7u, 8u}) {
        gl::EnableVertexAttribArray(index);
        gl::VertexAttribDivisor(index, 1);
    }
    gl::BindVertexArray(0);
}

std::vector<CityRenderer::BeaconLens> CityRenderer::beaconAtlas(const std::string& meshPath, const std::string& diffuse) {
    // Rectangles identify the warning-lamp islands in the shipped diffuse
    // and illumination atlases. The 1920s models lack modern light bars.
    enum Colour { Red, Blue, White, Amber };
    constexpr Vec3 colours[] = {{1.0f, 0.035f, 0.012f}, {0.035f, 0.26f, 1.0f},
                                {0.88f, 0.96f, 1.0f}, {1.0f, 0.49f, 0.045f}};
    using Box = std::array<int, 5>;
    const auto atlas = [&](int width, int height, std::initializer_list<Box> boxes) {
        std::vector<BeaconLens> lenses;
        for (const Box& box : boxes)
            lenses.push_back({{float(box[0]) / width, float(box[1]) / height,
                               float(box[2]) / width, float(box[3]) / height}, colours[box[4]]});
        return lenses;
    };
    const auto matches = [&](std::string_view location, std::string_view texture) {
        return meshPath.find(location) != std::string::npos && toLower(diffuse) == texture;
    };
    if (matches("metro/objects/vehicles/era2/ambulance/", "ambulance.dds"))
        return atlas(256, 128, {{8, 0, 27, 48, Blue}});
    if (matches("metro/objects/vehicles/era2/fire-engine/", "fire-engine.dds"))
        return atlas(256, 128, {{201, 106, 256, 128, Blue}});
    if (matches("metro/objects/vehicles/era2/police-car/", "police car.dds"))
        return atlas(256, 128, {{92, 0, 141, 15, Blue}});
    if (matches("metro/objects/vehicles/era3/ambulance/", "ambulance.dds"))
        return atlas(256, 128, {{204, 100, 231, 124, Blue}});
    if (matches("metro/objects/vehicles/era3/fire-engine/", "fire-engine.dds"))
        return atlas(512, 256, {{101, 72, 116, 87, Blue}, {101, 103, 116, 119, Blue}, {209, 224, 244, 246, Blue}});
    if (matches("metro/objects/vehicles/era3/police-car/", "police-car.dds"))
        return atlas(256, 128, {{171, 119, 184, 128, Blue}, {241, 119, 256, 128, Blue}});
    if (matches("metro/objects/vehicles/era4/ambulance/", "ambulance.dds"))
        return atlas(256, 128, {{27, 51, 77, 75, Blue}});
    if (matches("metro/objects/vehicles/era4/fire-engine/", "fire-engine.dds"))
        return atlas(256, 128, {{49, 115, 75, 128, Blue}, {111, 114, 121, 126, Blue}, {192, 109, 220, 128, Blue}});
    if (matches("metro/objects/vehicles/era4/police-car/", "policecar.dds"))
        return atlas(256, 128, {{175, 0, 224, 19, Blue}});
    if (matches("addons/usa/vehicles/ny/ambulance/", "ny_ambulance.dds"))
        return atlas(512, 256, {{180, 58, 216, 77, White}, {180, 77, 216, 96, Amber}, {180, 95, 216, 115, Red},
                               {225, 118, 242, 134, Red}, {298, 118, 315, 134, Red}, {334, 118, 351, 134, White},
                               {395, 118, 411, 134, White}, {460, 118, 477, 134, Red}});
    if (matches("addons/usa/vehicles/ny/fire-engine/", "ny-fire engine.dds"))
        return atlas(512, 256, {{142, 149, 157, 166, Red}, {281, 140, 297, 157, Red}, {403, 147, 418, 165, Red},
                               {423, 147, 438, 163, Red}, {496, 147, 511, 164, Red}, {442, 132, 490, 144, Amber}});
    if (matches("addons/usa/vehicles/ny/police/", "ny-police.dds"))
        return atlas(256, 128, {{116, 0, 146, 16, Red}});
    if (matches("addons/usa/vehicles/sf/ambulance/", "sf-ambulance.dds"))
        return atlas(256, 128, {{10, 56, 65, 76, Red}, {102, 58, 122, 74, Red}, {124, 58, 140, 74, White},
                               {183, 58, 201, 74, White}, {205, 58, 223, 74, Red}});
    if (matches("addons/usa/vehicles/sf/fire-engine/", "sf-fire engine.dds"))
        return atlas(512, 256, {{98, 41, 179, 59, Red}, {386, 97, 426, 126, Red}});
    if (matches("addons/usa/vehicles/sf/police/", "sf-police.dds"))
        return atlas(256, 128, {{102, 0, 151, 19, Blue}, {151, 0, 181, 19, Red}});
    if (matches("addons/tokyo/vehicles/era3/ambulance/", "ambulance.dds"))
        return atlas(256, 128, {{17, 71, 64, 90, Red}, {28, 112, 56, 125, Red}});
    if (matches("addons/tokyo/vehicles/era3/fire-engine/", "era1_fire-engine.dds"))
        return atlas(512, 256, {{108, 16, 119, 29, Blue}, {108, 87, 119, 104, Blue}, {0, 146, 26, 187, Red},
                               {0, 219, 26, 256, Red}, {38, 138, 54, 153, Red}});
    if (matches("addons/tokyo/vehicles/era3/police-car/", "police-car.dds"))
        return atlas(256, 128, {{30, 107, 64, 128, Red}});
    if (matches("addons/tokyo/vehicles/era4/ambulance/", "ambulance.dds"))
        return atlas(256, 128, {{0, 81, 21, 128, Red}, {227, 72, 256, 115, Red}});
    if (matches("addons/tokyo/vehicles/era4/fire-engine/", "era2_fire-engine.dds"))
        return atlas(256, 128, {{0, 99, 13, 118, Red}, {23, 99, 42, 118, Red}, {31, 60, 45, 73, Amber}});
    if (matches("addons/tokyo/vehicles/era4/police-car/", "era2_police.dds"))
        return atlas(256, 128, {{165, 105, 201, 128, Red}});
    return {};
}

void CityRenderer::configureEmergencyVehicle(Batch& batch, const std::string& meshPath) {
    batch.rotatingBeacon = meshPath.find("/era2/") != std::string::npos || meshPath.find("/era3/") != std::string::npos;
    if (!std::any_of(batch.parts.begin(), batch.parts.end(), [](const Part& p) { return !p.beaconLenses.empty(); })) return;
    // Locate the textured warning lights on the actual mesh, so their light
    // reaches the street and nearby surfaces from the appropriate height.
    const ObjectMesh model = ObjectMesh::parse(vfs_.read(meshPath));
    const Mesh& mesh = model.mesh;
    std::array<unsigned, 2> samples{};
    for (const Part& part : batch.parts) {
        if (part.beaconLenses.empty()) continue;
        const auto end = std::min<std::size_t>(part.first + static_cast<std::size_t>(part.count), mesh.indices.size());
        for (std::size_t i = part.first; i + 2 < end; i += 3) {
            const Vertex& a = mesh.vertices[mesh.indices[i]];
            const Vertex& b = mesh.vertices[mesh.indices[i + 1]];
            const Vertex& c = mesh.vertices[mesh.indices[i + 2]];
            const Vec2 u = part.swapUv ? a.uv2 : a.uv, v = part.swapUv ? b.uv2 : b.uv, w = part.swapUv ? c.uv2 : c.uv;
            const float x = (u.x + v.x + w.x) / 3, y = (u.y + v.y + w.y) / 3;
            const Vec2 uv{x - std::floor(x), y - std::floor(y)};
            const Vec3 position = (a.position + b.position + c.position) * (1.0f / 3);
            for (const BeaconLens& lens : part.beaconLenses) {
                if (uv.x < lens.uv[0] || uv.y < lens.uv[1] || uv.x > lens.uv[2] || uv.y > lens.uv[3]) continue;
                const auto side = position.x < batch.mesh->center.x ? 0u : 1u;
                batch.beacons[side].position = batch.beacons[side].position + position;
                batch.beacons[side].color = batch.beacons[side].color + lens.color;
                ++samples[side];
                break;
            }
        }
    }
    for (std::size_t side = 0; side < samples.size(); ++side) {
        if (!samples[side]) continue;
        auto& light = batch.beacons[side];
        light.position = light.position * (1.0f / samples[side]);
        light.color = light.color * (1.0f / samples[side]);
        light.valid = true;
    }
    if (!batch.beacons[0].valid && !batch.beacons[1].valid) {
        // Very small light islands can be missed by triangle-centre sampling.
        for (const Part& part : batch.parts) {
            if (part.beaconLenses.empty()) continue;
            batch.beacons[0] = {{batch.mesh->center.x, batch.mesh->boundsMax.y - 0.1f, batch.mesh->center.z},
                                part.beaconLenses.front().color, true};
            break;
        }
    }
}

std::vector<CityRenderer::Part> CityRenderer::loadParts(const GpuMesh& mesh, const std::string& meshPath, const ObjectDef* def, unsigned variationIndex,
                                                       bool tint) {
    const std::string variation = def && variationIndex ? def->variationMaterials[variationIndex - 1] : std::string();
    Material replacement;
    if (!variation.empty() && vfs_.exists(variation)) replacement = Material::parse(vfs_.read(variation));

    std::vector<Part> parts;
    for (const SubMesh& s : mesh.subMeshes) {
        if (!s.indexCount) continue;
        Part part;
        part.first = s.firstIndex;
        part.count = static_cast<GLsizei>(s.indexCount);
        part.diffuse = part.occlusion = textures_.white().id;

        std::string folder = parentPath(meshPath);
        const std::string path = folder + "/" + s.material + ".material";
        Material m;
        if (!replacement.name.empty() && replacement.name == s.material) {
            m = replacement;
            folder = parentPath(variation);
        } else if (vfs_.exists(path)) {
            m = Material::parse(vfs_.read(path));
        } else {
            log::debug("no material " + path);
        }
        if (!m.diffuse.empty()) part.diffuse = textures_.get(folder + "/" + m.diffuse).id;
        if (!m.occlusion.empty()) part.occlusion = textures_.get(folder + "/" + m.occlusion).id;
        if (!m.normal.empty()) part.normal = textures_.get(folder + "/" + m.normal).id;
        if (!m.specular.empty()) part.specular = textures_.get(folder + "/" + m.specular).id;
        if (!m.illumination.empty()) part.illumination = textures_.get(folder + "/" + m.illumination).id;
        // A missing file gives white, which means nothing in these maps.
        for (GLuint* map : {&part.normal, &part.specular, &part.illumination})
            if (*map == textures_.white().id) *map = 0;
        if (def && (kindOf(def) == Batch::Kind::Building || def->stop) && part.specular) {
            // The specular maps of monuments, machinery and outdoor leisure
            // objects also contain bright metal. Infer windows only on indoor
            // building categories, or where a native light map confirms them.
            const std::string& category = def->category;
            if (part.illumination || def->stop || category == "residential" || category == "blockhouses" ||
                category == "commercial" || category == "workplace" || category == "government")
                part.windowSpecular = folder + "/" + m.specular;
        }
        part.tinted = (tint || (def && !def->colorMap.empty())) && m.alpha != Material::Alpha::None;
        // The spruce models retain their needles; other trees may also use the
        // atlas's upper-left sprites for branches covered in deciduous leaves.
        part.seasonalLeaves = kindOf(def) == Batch::Kind::Tree && part.tinted &&
            !meshPath.ends_with("/tree04.object") && !meshPath.ends_with("/tree05.object");
        part.beaconLenses = beaconAtlas(meshPath, m.diffuse);
        switch (kindOf(def)) {
        case Batch::Kind::Way:
            // The game supplies separate sidewalk and roadway materials.
            part.snowRetention = m.diffuse.starts_with("sidewalks") || m.name == "walkways"
                ? (m.diffuse.find("grass") != std::string::npos ? 1.15f : 0.80f)
                : 0.24f;
            break;
        case Batch::Kind::Tree:
            part.snowRetention = 0.43f;
            break;
        default:
            break;
        }
        // Private cars use the original era palettes, including when their
        // material is opaque. Some older diffuse maps have no paint alpha.
        if (def && def->name.starts_with("era") && !def->colorMap.empty() && m.alpha == Material::Alpha::None && !m.diffuse.empty()) {
            // Include the Japanese kei cars, SUVs and delivery vehicles too.
            // Riders and liveried trailers require an authored paint mask.
            const bool infer = meshPath.find("motorcycle") == std::string::npos && meshPath.find("scooter") == std::string::npos &&
                               meshPath.find("trailer") == std::string::npos;
            const GLuint paint = textures_.vehiclePaint(folder + "/" + m.diffuse, m.specular.empty() ? "" : folder + "/" + m.specular, infer);
            if (paint) {
                part.diffuse = paint;
                part.tinted = true;
            }
        }
        part.alphaTest = m.alpha == Material::Alpha::Test && (!part.tinted || tint || (def && def->type == "GRID_ITEM_TREE"));
        part.swapUv = m.swapUv() && mesh.hasUv2;
        part.opacity = m.opacity;
        if (m.diffuse.empty() && !m.name.empty()) {
            // 0x80 is the neutral value of the game's fixed-function materials.
            const auto channel = [&](int shift) { return std::min(1.0f, static_cast<float>(m.color >> shift & 255) / 128); };
            part.color = {channel(0), channel(8), channel(16)};
        }
        if (def && std::find(def->additiveMaterials.begin(), def->additiveMaterials.end(), s.material) != def->additiveMaterials.end())
            part.pass = Part::Pass::Additive;
        else if (m.decal()) part.pass = Part::Pass::Decal;
        else if ((m.alpha == Material::Alpha::Blend && !part.tinted) || m.opacity < 1) part.pass = Part::Pass::Blend;
        parts.push_back(part);
    }
    return parts;
}

void CityRenderer::configureStreetLamp(Batch& b, const ObjectDef* def) {
    if (!def || !b.mesh) return;
    const std::string& path = def->meshPath;
    const std::string identity = toLower(def->name + " " + path);
    b.eiffel = identity.find("eiffel") != std::string::npos;
    b.amusement = identity.find("amusement-park") != std::string::npos || identity.find("merry-go-round") != std::string::npos || identity.find("ferris-wheel") != std::string::npos;
    b.station = (identity.find("station") != std::string::npos || identity.find("platform") != std::string::npos ||
        identity.find("metrou_stairs") != std::string::npos) &&
        (identity.find("metro") != std::string::npos || def->stop || def->tunnel);
    b.monument = !b.eiffel && (identity.find("notre") != std::string::npos ||
        identity.find("louvre") != std::string::npos || identity.find("arc_of_triumph") != std::string::npos ||
        identity.find("arc_de_triomphe") != std::string::npos ||
        def->category == "monument" || def->category == "landmark");
    if (path.find("street-light") == std::string::npos && path.find("streetlight") == std::string::npos &&
        path.find("streetlamp") == std::string::npos && path.find("platformlamp") == std::string::npos &&
        path.find("railyardlamp") == std::string::npos && path.find("lightingtower") == std::string::npos &&
        path.find("apronlamp") == std::string::npos) return;
    // Get the housing bounds without New York's large decorative glow mesh.
    const ObjectMesh object = ObjectMesh::parse(vfs_.read(path));
    const float inf = std::numeric_limits<float>::max();
    Vec3 low{inf, inf, inf}, high{-inf, -inf, -inf};
    Vec3 glowLow = low, glowHigh = high;
    for (const SubMesh& part : object.mesh.subMeshes) {
        const bool glow = toLower(part.material).find("glow") != std::string::npos;
        Vec3& lo = glow ? glowLow : low;
        Vec3& hi = glow ? glowHigh : high;
        for (std::size_t i = part.firstIndex; i < std::size_t(part.firstIndex) + part.indexCount; ++i) {
            const Vec3 p = object.mesh.vertices[object.mesh.indices[i]].position;
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    }
    if (high.y < 1.0f || high.y > 40.0f) return;
    const auto end = [](float lo, float hi) {
        return hi - lo > 1.2f ? (std::abs(hi) > std::abs(lo) ? hi - 0.23f : lo + 0.23f) : (lo + hi) * 0.5f;
    };
    b.lampAnchor = {end(low.x, high.x), high.y - 0.40f, end(low.z, high.z)};
    if (glowHigh.x > glowLow.x && glowHigh.z > glowLow.z) {
        // Authored glow is centred on the source in the original model.
        b.lampAnchor.x = (glowLow.x + glowHigh.x) * 0.5f;
        b.lampAnchor.z = (glowLow.z + glowHigh.z) * 0.5f;
    }
    const bool historic = path.find("old") != std::string::npos || path.find("street-light01") != std::string::npos;
    b.lampRadius = std::clamp(b.lampAnchor.y * 2.5f, 10.0f, 26.0f) * (historic ? 1.0f : -1.0f);
    b.streetLamp = true;
}

void CityRenderer::updateStreetLights() {
    if (!streetLightsDirty_ || !mapWidth_ || !mapDepth_) return;
    streetLightsDirty_ = false;
    streetLightCell_ = cellSize_ * 2;
    const int w = static_cast<int>((mapWidth_ + 1) / 2), h = static_cast<int>((mapDepth_ + 1) / 2);
    const int stride = w * 2;
    using Light = std::array<float, 4>;
    std::vector<Light> field(static_cast<std::size_t>(stride) * h);
    std::vector<float> nearest(field.size(), std::numeric_limits<float>::max());
    std::size_t lamps = 0;
    for (const Batch& b : batches_) {
        if (!b.streetLamp || b.light) continue;
        for (const Instance& instance : b.instances) {
            if (instance.y < -1000) continue;
            const float c = std::cos(instance.yaw), s = std::sin(instance.yaw);
            const float lx = b.lampAnchor.x * instance.scaleX, lz = b.lampAnchor.z * instance.scaleZ;
            const Vec3 p{instance.x + lx * c + lz * s, instance.y + b.lampAnchor.y, instance.z - lx * s + lz * c};
            const float radius = std::abs(b.lampRadius);
            const Light lamp{p.x, p.y, p.z, b.lampRadius};
            ++lamps;
            const int x0 = std::max(0, static_cast<int>(std::floor((p.x - radius) / streetLightCell_)));
            const int x1 = std::min(w - 1, static_cast<int>(std::floor((p.x + radius) / streetLightCell_)));
            const int z0 = std::max(0, static_cast<int>(std::floor((p.z - radius) / streetLightCell_)));
            const int z1 = std::min(h - 1, static_cast<int>(std::floor((p.z + radius) / streetLightCell_)));
            for (int z = z0; z <= z1; ++z) {
                for (int x = x0; x <= x1; ++x) {
                    const float dx = (x + 0.5f) * streetLightCell_ - p.x, dz = (z + 0.5f) * streetLightCell_ - p.z;
                    const float distance = (dx * dx + dz * dz) / (radius * radius);
                    if (distance >= 1) continue;
                    const std::size_t i = static_cast<std::size_t>(z) * stride + x;
                    const std::size_t second = i + w;
                    if (distance < nearest[i]) {
                        nearest[second] = nearest[i];
                        field[second] = field[i];
                        nearest[i] = distance;
                        field[i] = lamp;
                    } else if (distance < nearest[second]) {
                        nearest[second] = distance;
                        field[second] = lamp;
                    }
                }
            }
        }
    }
    if (streetLightTexture_) glDeleteTextures(1, &streetLightTexture_);
    streetLightTexture_ = mapTexture(GL_RGBA32F, GL_RGBA, GL_FLOAT, stride, h, field.data());
    log::info("night lighting: " + std::to_string(lamps) + " placed lamps");
}

void CityRenderer::setCity(const City& city) {
    clear();
    const GridMap& map = city.map;
    mapWidth_ = map.width;
    mapDepth_ = map.depth;
    cellSize_ = map.cellSize;

    std::vector<std::int16_t> heights(map.cells.size());
    std::vector<std::uint16_t> attributes(map.cells.size() * 2);
    for (std::size_t i = 0; i < map.cells.size(); ++i) {
        heights[i] = map.cells[i].height;
        attributes[i * 2] = map.cells[i].attributes;
        attributes[i * 2 + 1] = city.pavedMask[i];
    }
    heightTexture_ = mapTexture(GL_R16I, GL_RED_INTEGER, GL_SHORT, map.width, map.depth, heights.data());
    attributeTexture_ = mapTexture(GL_RG16UI, GL_RG_INTEGER, GL_UNSIGNED_SHORT, map.width, map.depth, attributes.data());
    heights_ = std::move(heights);
    attributes_ = std::move(attributes);
    blocksX_ = (map.width + (1u << kBlockShift) - 1) >> kBlockShift;
    blocksZ_ = (map.depth + (1u << kBlockShift) - 1) >> kBlockShift;
    dug_.assign(std::size_t(blocksX_) * blocksZ_, 0);
    earthTexture_ = textures_.get("metro/graphics/earth.dds").id;
    for (std::size_t i = 0; i < groundTextures_.size(); ++i)
        groundTextures_[i] = textures_.get("metro/graphics/" + std::string(kGroundTextures[i]) + ".dds").id;
    waterTexture_ = textures_.get("metro/graphics/water-n.dds").id;

    for (std::uint32_t z = 0; z < map.depth; z += kChunkCells)
        for (std::uint32_t x = 0; x < map.width; x += kChunkCells) {
            std::int16_t low = map.cell(x, z).height, high = low;
            for (std::uint32_t j = z; j <= std::min(z + kChunkCells, map.depth - 1); ++j)
                for (std::uint32_t i = x; i <= std::min(x + kChunkCells, map.width - 1); ++i) {
                    low = std::min(low, map.cell(i, j).height);
                    high = std::max(high, map.cell(i, j).height);
                }
            const float half = kChunkCells * cellSize_ / 2, rise = static_cast<float>(high - low) * GridMap::kHeightUnit / 2;
            Chunk c;
            c.x = x;
            c.z = z;
            c.center = {static_cast<float>(x) * cellSize_ + half, static_cast<float>(low) * GridMap::kHeightUnit + rise, static_cast<float>(z) * cellSize_ + half};
            c.radius = std::sqrt(2 * half * half + rise * rise);
            chunks_.push_back(c);
        }

    std::map<std::pair<const ObjectDef*, unsigned>, std::size_t> index;
    std::vector<std::pair<std::uint32_t, std::pair<std::size_t, std::size_t>>> where; // item, batch before the erase, instance
    for (const Placement& p : city.placements) {
        const unsigned variation = p.variation && !p.def->variationMaterials[p.variation - 1].empty() ? p.variation : 0;
        const auto [it, added] = index.try_emplace({p.def, variation}, batches_.size());
        if (added) {
            Batch b;
            b.mesh = loadMesh(p.def->meshPath);
            if (b.mesh) b.parts = loadParts(*b.mesh, p.def->meshPath, p.def, variation);
            b.hiddenFar = p.def->hiddenFar;
            b.tunnel = p.def->tunnel;
            b.reach = std::hypot(static_cast<float>(p.def->width), static_cast<float>(p.def->length)) * cellSize_ / 2;
            b.kind = kindOf(p.def);
            configureStreetLamp(b, p.def);
            if (b.amusement && b.mesh) {
                const std::string path = p.def->meshPath;
                const std::string folder = parentPath(path) + "/";
                const bool wheel = toLower(path).find("ferris-wheel") != std::string::npos;
                const bool carousel = toLower(path).find("merry-go-round") != std::string::npos;
                const std::string skeletonPath = folder + (wheel ? "ferris-wheel_scene.skeleton" : "merry-go-round_scene.skeleton");
                const std::string animationPath = folder + (wheel ? "ferris-wheel_anim.animation" : "merry-go-round.animation");
                if ((wheel || carousel) && vfs_.exists(skeletonPath) && vfs_.exists(animationPath)) {
                    try {
                        const ObjectMesh object = ObjectMesh::parse(vfs_.read(path));
                        const Skeleton skeleton = Skeleton::parse(vfs_.read(skeletonPath));
                        const Animation animation = Animation::parse(vfs_.read(animationPath));
                        std::vector<Pose> rest;
                        for (const auto& bone : skeleton.bones) rest.push_back(bone.rest);
                        const auto restMatrices = skeleton.worldMatrices(rest);
                        constexpr int frames = 30;
                        b.animationSeconds = std::max(0.1f, animation.duration / (carousel ? 0.25f : 1.0f));
                        for (int frame = 0; frame < frames; ++frame) {
                            const std::string key = path + "#ride" + std::to_string(frame);
                            GpuMesh& mesh = meshes_[key];
                            if (!mesh.vao) {
                                const float time = animation.duration * static_cast<float>(frame) / frames;
                                const auto vertices = skinVertices(object.mesh, restMatrices, skeleton.worldMatrices(animation.sample(skeleton, time)));
                                upload(mesh, object, object.mesh, vertices);
                            }
                            b.animation.push_back(&mesh);
                        }
                    } catch (const std::exception& e) {
                        b.animation.clear();
                        log::warning("ride animation " + path + ": " + e.what());
                    }
                }
            }
            batches_.push_back(std::move(b));
        }
        Batch& b = batches_[it->second];
        if (b.mesh) {
            where.push_back({p.item, {it->second, b.instances.size()}});
            b.instances.push_back({p.position.x, p.position.y, p.position.z, p.yaw, p.def->scaleX, p.def->scaleZ, 0, p.tint.x, p.tint.y, p.tint.z});
        }
    }
    std::vector<std::size_t> kept(batches_.size());
    for (std::size_t i = 0, n = 0; i < batches_.size(); ++i) kept[i] = batches_[i].mesh ? n++ : 0;
    itemInstance_.clear();
    marked_.clear();
    overlaid_.clear();
    for (const auto& [item, at] : where) itemInstance_[item] = {kept[at.first], at.second};
    std::erase_if(batches_, [](const Batch& b) { return !b.mesh; });

    // The lighter versions, after all the others: the places kept in itemInstance_ stay right.
    for (const auto& [key, before] : index) {
        const auto light = meshes_.find(key.first->meshPath + kLightSuffix);
        if (light == meshes_.end()) continue;
        Batch b;
        b.light = true;
        b.mesh = &light->second;
        b.parts = loadParts(*b.mesh, key.first->meshPath, key.first, key.second);
        b.kind = kindOf(key.first);
        const Batch& original = batches_[kept[before]];
        b.streetLamp = original.streetLamp;
        b.eiffel = original.eiffel;
        b.amusement = original.amusement;
        b.station = original.station;
        b.monument = original.monument;
        b.lampAnchor = original.lampAnchor;
        b.lampRadius = original.lampRadius;
        batches_[kept[before]].lightBatch = batches_.size();
        batches_.push_back(std::move(b));
    }
    // City placements keep their transforms until they are demolished.
    // Calculate their world-space culling spheres once, including the mesh's offset.
    for (Batch& b : batches_) {
        if (!b.mesh || b.light) continue;
        b.staticBounds.reserve(b.instances.size());
        const Vec3 local = b.mesh->center;
        for (const Instance& instance : b.instances) {
            const float c = std::cos(instance.yaw), sn = std::sin(instance.yaw);
            const float scale = std::max(1.0f, std::max(instance.scaleX, instance.scaleZ));
            b.staticBounds.push_back({
                {instance.x + local.x * c + local.z * sn, instance.y + local.y,
                 instance.z - local.x * sn + local.z * c}, b.mesh->radius * scale});
        }
    }
    log::info("renderer: " + std::to_string(meshes_.size()) + " meshes, " + std::to_string(batches_.size()) + " batches");
}

void CityRenderer::updateGround(const City& city, const std::array<std::uint32_t, 4>& c) {
    if (!attributeTexture_ || c[2] <= c[0] || c[3] <= c[1]) return;
    const std::uint32_t w = c[2] - c[0], h = c[3] - c[1];
    std::vector<std::uint16_t> attributes;
    attributes.reserve(std::size_t(w) * h * 2);
    for (std::uint32_t z = c[1]; z < c[3]; ++z)
        for (std::uint32_t x = c[0]; x < c[2]; ++x) {
            const std::size_t i = std::size_t(z) * city.map.width + x;
            attributes_[i * 2] = city.map.cell(x, z).attributes;
            attributes_[i * 2 + 1] = static_cast<std::uint16_t>(city.pavedMask[i] | (attributes_[i * 2 + 1] & 0x100));
            attributes.push_back(attributes_[i * 2]);
            attributes.push_back(attributes_[i * 2 + 1]);
        }
    bindTexture(0, attributeTexture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(c[0]), static_cast<GLint>(c[1]), static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RG_INTEGER,
                    GL_UNSIGNED_SHORT, attributes.data());
}

void CityRenderer::markItems(const std::vector<std::uint32_t>& items) {
    if (items == marked_) return;
    const auto shift = [&](float by) {
        for (const std::uint32_t item : marked_)
            if (const auto it = itemInstance_.find(item); it != itemInstance_.end() && it->second.first < batches_.size())
                batches_[it->second.first].instances[it->second.second].red += by;
    };
    shift(-kMark);
    marked_ = items;
    shift(kMark);
}

void CityRenderer::overlayItems(const std::vector<std::pair<std::uint32_t, std::uint32_t>>& items) {
    if (items == overlaid_) return;
    const auto paint = [&](std::uint32_t item, std::uint32_t argb) {
        const auto it = itemInstance_.find(item);
        if (it == itemInstance_.end() || it->second.first >= batches_.size()) return;
        float* o = batches_[it->second.first].instances[it->second.second].overlay;
        for (int i = 0; i < 4; ++i) o[i] = static_cast<float>(argb >> (i == 3 ? 24 : 16 - 8 * i) & 0xFF) / 255.0f;
    };
    for (const auto& [item, argb] : overlaid_) paint(item, 0);
    overlaid_ = items;
    for (const auto& [item, argb] : overlaid_) paint(item, argb);
}

void CityRenderer::hideItem(std::uint32_t item) {
    // Sent far below the ground, out of every view.
    if (const auto it = itemInstance_.find(item); it != itemInstance_.end() && it->second.first < batches_.size()) {
        Batch& b = batches_[it->second.first];
        b.instances[it->second.second].y = -1e6f;
        if (b.streetLamp) streetLightsDirty_ = true;
    }
    shadowsValid_ = false;
}

void CityRenderer::setAgentKinds(const std::vector<AgentKind>& kinds) {
    std::erase_if(batches_, [](const Batch& b) { return b.agents; });
    agentBatch_.clear();
    for (const AgentKind& kind : kinds) {
        agentBatch_.push_back(batches_.size());
        const std::string& path = kind.def->meshPath;
        for (std::size_t frame = 0; frame < (kind.walk ? kind.walk->frames.size() : 1); ++frame) {
            Batch b;
            b.agents = true;
            b.tunnel = kind.def->tunnel;
            b.kind = kind.walk ? Batch::Kind::Person : kindOf(kind.def) == Batch::Kind::Other ? Batch::Kind::Vehicle : kindOf(kind.def);
            // All purchased land vehicles (including units in DLC articulated
            // buses, trams and metro trains) use the same on-board lamp flags.
            const int type = kind.def->transport;
            const bool land = (type >= 0 && type <= 2) || type == 7 ||
                (kind.def->frontOffset > 0 && (path.find("/bus") != std::string::npos ||
                 path.find("/tram") != std::string::npos || path.find("/metro") != std::string::npos));
            b.roadVehicle = b.kind == Batch::Kind::Vehicle && (kind.def->name.starts_with("era") || land);
            b.emergencyVehicle = b.roadVehicle && (kind.def->name.ends_with("-ambulance") ||
                kind.def->name.ends_with("-fire-engine") || kind.def->name.ends_with("-police-car"));
            b.publicVehicle = b.kind == Batch::Kind::Vehicle && !kind.def->name.starts_with("era") && (land || type == 3);
            b.reach = std::hypot(static_cast<float>(kind.def->width), static_cast<float>(kind.def->length)) * cellSize_ / 2;
            if (kind.walk) {
                GpuMesh& g = meshes_[path + "#" + std::to_string(frame)];
                if (!g.vao) upload(g, kind.walk->mesh, kind.walk->mesh.mesh, kind.walk->frames[frame]);
                b.mesh = &g;
                b.parts = frame ? batches_.back().parts : loadParts(g, path, kind.def, 0);
            } else {
                b.mesh = loadMesh(path);
                if (b.mesh) b.parts = loadParts(*b.mesh, path, kind.def, 0);
                configureStreetLamp(b, kind.def);
                if (b.emergencyVehicle && b.mesh) configureEmergencyVehicle(b, path);
                if (b.streetLamp) b.kind = Batch::Kind::Other;
            }
            batches_.push_back(std::move(b)); // kept without a mesh, agents count on the position
        }
    }
}

void CityRenderer::setAgents(const std::vector<Agent>& agents) {
    std::vector<std::array<float, 5>> lamps;
    for (Batch& b : batches_)
        if (b.agents) b.instances.clear();
    for (const Agent& a : agents) {
        if (a.kind >= agentBatch_.size()) continue;
        const std::size_t i = agentBatch_[a.kind] + a.frame;
        if (i < batches_.size() && batches_[i].mesh) {
            auto& instances = batches_[i].instances;
            instances.push_back({a.position.x, a.position.y, a.position.z, a.yaw, 1, 1, a.pitch, a.tint.x + (a.marked ? kMark : 0), a.tint.y, a.tint.z});
            instances.back().lights = static_cast<float>(a.lights);
            if (batches_[i].streetLamp)
                lamps.push_back({static_cast<float>(a.kind), a.position.x, a.position.y, a.position.z, a.yaw});
        }
    }
    if (lamps != streetAgentPositions_) {
        streetAgentPositions_ = std::move(lamps);
        streetLightsDirty_ = true;
    }
}

float CityRenderer::setSingleObject(const std::string& meshPath, bool emergencyPreview) {
    clear();
    const GpuMesh* mesh = loadMesh(meshPath);
    if (!mesh) return 0;
    Batch b;
    b.mesh = mesh;
    b.parts = loadParts(*mesh, meshPath, nullptr, 0);
    const bool vehicle = meshPath.find("/vehicles/") != std::string::npos || meshPath.find("/vehiclepack") != std::string::npos;
    if (vehicle) {
        const bool land = meshPath.find("/bus") != std::string::npos || meshPath.find("/tram") != std::string::npos ||
                          meshPath.find("/metro") != std::string::npos;
        b.kind = Batch::Kind::Vehicle;
        b.roadVehicle = land || meshPath.find("/era") != std::string::npos;
        b.publicVehicle = land || meshPath.find("/waterbus") != std::string::npos;
        b.emergencyVehicle = meshPath.find("/ambulance/") != std::string::npos || meshPath.find("/fire-engine/") != std::string::npos || meshPath.find("/police") != std::string::npos;
        if (b.emergencyVehicle) configureEmergencyVehicle(b, meshPath);
    }
    b.instances.push_back({-mesh->center.x, -mesh->center.y, -mesh->center.z, 0, 1, 1, 0, 1, 1, 1});
    if (vehicle) b.instances.back().lights = b.emergencyVehicle && emergencyPreview ? 31 : 7;
    batches_.push_back(std::move(b));
    return mesh->radius;
}

void CityRenderer::setLoose(const std::vector<Loose>& objects) {
    for (const auto& [path, batch] : looseBatch_) batches_[batch].instances.clear();
    for (const Loose& o : objects) {
        auto found = looseBatch_.find(o.mesh);
        if (found == looseBatch_.end()) {
            const GpuMesh* mesh = loadMesh(o.mesh);
            if (!mesh) continue;
            Batch b;
            b.mesh = mesh;
            b.parts = loadParts(*mesh, o.mesh, nullptr, 0, true);
            batches_.push_back(std::move(b));
            found = looseBatch_.emplace(o.mesh, batches_.size() - 1).first;
        }
        batches_[found->second].instances.push_back({o.position.x, o.position.y, o.position.z, o.yaw, 1, 1, 0, o.tint.x, o.tint.y, o.tint.z});
    }
}

RenderStats CityRenderer::drawOver(const Camera& camera, int x, int y, int width, int height, const RenderOptions& options) {
    RenderStats stats;
    if (width <= 0 || height <= 0) return stats;
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(x, y, width, height);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, width, height);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClear(GL_DEPTH_BUFFER_BIT);
    const Mat4 vp = camera.viewProjection(static_cast<float>(width) / static_cast<float>(height));
    updateEmergencyLights(camera, 0, options);
    setCommon(objectShader_, vp, camera, options, false);
    const Vec3 eye = camera.eye();
    View view{Frustum(vp)};
    view.eye = &eye;
    cull(view, stats);
    drawObjects(false, options, stats);
    drawObjects(true, options, stats);
    gl::BindVertexArray(0);
    gl::ActiveTexture(GL_TEXTURE0);
    glDisable(GL_DEPTH_TEST);
    return stats;
}

void CityRenderer::updateEmergencyLights(const Camera& camera, float seconds, const RenderOptions& options) {
    emergencyLights_.clear();
    if (options.underground || !options.agents || (options.overview && camera.distance > 650.0f)) return;
    const Vec3 eye = camera.eye();
    const auto smooth = [](float lo, float hi, float v) {
        const float t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    for (const Batch& batch : batches_) {
        if (!batch.emergencyVehicle || !batch.mesh) continue;
        for (const Instance& instance : batch.instances) {
            if (!(static_cast<int>(instance.lights) & 8)) continue;
            const Vec3 origin{instance.x, instance.y, instance.z};
            if (length(origin - eye) > 450.0f) continue;
            const float c = std::cos(instance.yaw), s = std::sin(instance.yaw);
            for (std::size_t side = 0; side < batch.beacons.size(); ++side) {
                const BeaconSource& source = batch.beacons[side];
                if (!source.valid) continue;
                const float time = seconds * (batch.rotatingBeacon ? 1.8f : 1.7f) + side * 0.5f;
                const float phase = time - std::floor(time);
                const float shine = batch.rotatingBeacon
                    ? 0.15f + 0.85f * std::pow(std::max(0.0f, std::cos(phase * 2 * kPi)), 2.0f)
                    : 1.0f - smooth(0.12f, 0.19f, phase) + smooth(0.22f, 0.25f, phase) * (1.0f - smooth(0.36f, 0.43f, phase));
                if (shine < 0.01f) continue;
                const Vec3 p = source.position;
                const Vec3 world = origin + Vec3{p.x * c + p.z * s, p.y + 0.15f, p.z * c - p.x * s};
                const float radius = std::clamp(5.0f + batch.mesh->radius, 6.0f, 12.0f);
                emergencyLights_.push_back({world, source.color * (shine * (1.0f + 2.5f * options.light.darkness)), radius});
            }
        }
    }
    std::sort(emergencyLights_.begin(), emergencyLights_.end(), [&](const EmergencyLight& a, const EmergencyLight& b) {
        return dot(a.position - eye, a.position - eye) < dot(b.position - eye, b.position - eye);
    });
    if (emergencyLights_.size() > 6) emergencyLights_.resize(6);
}

void CityRenderer::setCommon(const Shader& shader, const Mat4& viewProjection, const Camera& camera, const RenderOptions& options, bool shadows) const {
    shader.use();
    shader.set("uViewProjection", viewProjection);
    shader.set("uEye", camera.eye());
    shader.set("uFog", Vec2{options.fogStart, options.fogLength});
    const float altitude = std::max(0.0f, camera.eye().y - camera.target.y);
    shader.set("uFogStrength", options.fogStrength * (options.weatherFog ? 1.0f / (1.0f + altitude / 350.0f) : 1.0f));
    shader.set("uFogColor", options.light.fogColor);
    shader.set("uEmergencyLightCount", static_cast<int>(emergencyLights_.size()));
    for (std::size_t i = 0; i < emergencyLights_.size(); ++i) {
        const EmergencyLight& light = emergencyLights_[i];
        const std::string index = "[" + std::to_string(i) + "]";
        shader.set(("uEmergencyLightPosition" + index).c_str(), light.position.x, light.position.y, light.position.z, light.radius);
        shader.set(("uEmergencyLightColor" + index).c_str(), light.color);
    }
    shader.set("uToSun", options.light.toSun);
    shader.set("uSunColor", options.light.sunColor);
    shader.set("uAmbient", options.light.ambient);
    shader.set("uDarkness", options.light.darkness);
    const Atmosphere& a = options.atmosphere;
    shader.set("uWet", a.wetness);
    shader.set("uSnowCover", a.snowCover);
    shader.set("uSeason", a.spring, a.autumn, a.bare, a.dry);
    shader.set("uShadowMatrix", shadowMatrix_);
    shader.set("uShadowMap", kShadowUnit);
    shader.set("uShadows", shadows ? 1 : 0);
    const bool lamps = a.windows && options.light.darkness > 0 && !options.underground && streetLightTexture_;
    shader.set("uStreetLights", lamps ? 1 : 0);
    shader.set("uStreetLightCell", streetLightCell_);
    shader.set("uStreetLightMap", kStreetLightUnit);
    // Some drivers validate samplers even when the corresponding branch is
    // disabled. Keep a valid texture bound in daylight and in preview scenes.
    bindTexture(kStreetLightUnit, lamps ? streetLightTexture_ : textures_.white().id);
}

void CityRenderer::drawTerrain(const Camera& camera, const Frustum& frustum, RenderStats& stats) {
    // OpenGL 4.1 guarantees 16 units per stage: these and the shadow map fill
    // the fragment stage. The height map is only read by the vertex stage.
    bindTexture(0, attributeTexture_);
    terrainShader_.set("uAttributes", 0);
    for (int i = 0; i < kGroundTextureCount; ++i) {
        bindTexture(1 + i, groundTextures_[static_cast<std::size_t>(i)]);
        terrainShader_.set(("uGround[" + std::to_string(i) + "]").c_str(), 1 + i);
    }
    bindTexture(kShadowUnit + 1, heightTexture_);
    terrainShader_.set("uHeight", kShadowUnit + 1);
    terrainShader_.set("uCellSize", cellSize_);
    gl::BindVertexArray(terrainVao_);
    glEnable(GL_POLYGON_OFFSET_FILL); // objects win over ground at the same height
    glPolygonOffset(1, 1);
    for (const bool lower : {false, true}) {
        terrainShader_.set("uLower", lower ? 1 : 0);
        terrainShader_.set("uDrop", lower ? 0.25f : 0.0f);
        for (const Chunk& c : chunks_) {
            if (!frustum.sphereVisible(c.center, c.radius)) continue;
            const float distance = length(c.center - camera.eye()) - c.radius;
            const TerrainLod& lod = terrainLods_[distance < 700 ? 0 : distance < 1600 ? 1 : 2];
            terrainShader_.set("uChunk", Vec2{static_cast<float>(c.x), static_cast<float>(c.z)});
            glDrawElements(GL_TRIANGLES, lod.count, GL_UNSIGNED_SHORT, bufferOffset(static_cast<std::size_t>(lod.offset) * 2));
            ++stats.drawCalls;
            stats.triangles += static_cast<std::size_t>(lod.count) / 3;
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
}

float CityRenderer::surface(float x, float z) const {
    if (heights_.empty()) return 0;
    const auto at = [](float v, std::uint32_t n) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, static_cast<float>(n - 1))); };
    return static_cast<float>(heights_[std::size_t(at(z / cellSize_ + 0.5f, mapDepth_)) * mapWidth_ + at(x / cellSize_ + 0.5f, mapWidth_)]) * GridMap::kHeightUnit;
}

void CityRenderer::updateDug() {
    // A block is dug out where a tunnel piece reaches, and one cell around it,
    // as the engine counts them (GSystem.dll, FUN_100d4a50).
    std::vector<std::uint8_t> dug(dug_.size(), 0);
    for (const Batch& b : batches_) {
        if (!b.tunnel || b.light || !b.mesh) continue;
        for (const Instance& i : b.instances) {
            if (i.y < -1e5f) continue; // demolished
            const float r = b.reach + cellSize_;
            const auto block = [&](float v, std::uint32_t n) {
                return std::min(static_cast<std::uint32_t>(std::max(v / cellSize_, 0.0f)) >> kBlockShift, n - 1);
            };
            for (std::uint32_t z = block(i.z - r, blocksZ_); z <= block(i.z + r, blocksZ_); ++z)
                for (std::uint32_t x = block(i.x - r, blocksX_); x <= block(i.x + r, blocksX_); ++x) dug[std::size_t(z) * blocksX_ + x] = 1;
        }
    }
    if (dug == dug_) return;
    dug_ = std::move(dug);

    for (std::uint32_t z = 0; z < mapDepth_; ++z)
        for (std::uint32_t x = 0; x < mapWidth_; ++x) {
            std::uint16_t& a = attributes_[(std::size_t(z) * mapWidth_ + x) * 2 + 1];
            a = static_cast<std::uint16_t>(dug_[std::size_t(z >> kBlockShift) * blocksX_ + (x >> kBlockShift)] ? a | 0x100 : a & ~0x100);
        }
    bindTexture(0, attributeTexture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(mapWidth_), static_cast<GLsizei>(mapDepth_), GL_RG_INTEGER, GL_UNSIGNED_SHORT, attributes_.data());

    // Floor and walls: position, then normal.
    constexpr float kFloor = -0x800 * GridMap::kHeightUnit;
    std::vector<float> v;
    const auto corner = [&](std::uint32_t x, std::uint32_t z) {
        return static_cast<float>(heights_[std::size_t(std::min(z, mapDepth_ - 1)) * mapWidth_ + std::min(x, mapWidth_ - 1)]) * GridMap::kHeightUnit;
    };
    const auto quad = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) { // a b c d around
        for (const Vec3& p : {a, b, c, a, c, d}) v.insert(v.end(), {p.x, p.y, p.z, n.x, n.y, n.z});
    };
    const auto isDug = [&](int x, int z) {
        return x >= 0 && z >= 0 && x < static_cast<int>(blocksX_) && z < static_cast<int>(blocksZ_) && dug_[std::size_t(z) * blocksX_ + static_cast<std::size_t>(x)];
    };
    const std::uint32_t side = 1u << kBlockShift;
    for (std::uint32_t bz = 0; bz < blocksZ_; ++bz)
        for (std::uint32_t bx = 0; bx < blocksX_; ++bx) {
            if (!dug_[std::size_t(bz) * blocksX_ + bx]) continue;
            const std::uint32_t x0 = bx * side, z0 = bz * side, x1 = std::min(x0 + side, mapWidth_), z1 = std::min(z0 + side, mapDepth_);
            const float fx0 = static_cast<float>(x0) * cellSize_, fx1 = static_cast<float>(x1) * cellSize_;
            const float fz0 = static_cast<float>(z0) * cellSize_, fz1 = static_cast<float>(z1) * cellSize_;
            quad({fx0, kFloor, fz0}, {fx0, kFloor, fz1}, {fx1, kFloor, fz1}, {fx1, kFloor, fz0}, {0, 1, 0});
            const auto wall = [&](std::uint32_t ax, std::uint32_t az, std::uint32_t dx, std::uint32_t dz, std::uint32_t n, Vec3 inward) {
                for (std::uint32_t k = 0; k < n; ++k) {
                    const std::uint32_t px = ax + dx * k, pz = az + dz * k, qx = px + dx, qz = pz + dz;
                    const Vec3 p{static_cast<float>(px) * cellSize_, 0, static_cast<float>(pz) * cellSize_};
                    const Vec3 q{static_cast<float>(qx) * cellSize_, 0, static_cast<float>(qz) * cellSize_};
                    quad({p.x, kFloor, p.z}, {q.x, kFloor, q.z}, {q.x, corner(qx, qz), q.z}, {p.x, corner(px, pz), p.z}, inward);
                }
            };
            const int ix = static_cast<int>(bx), iz = static_cast<int>(bz);
            if (!isDug(ix - 1, iz)) wall(x0, z0, 0, 1, z1 - z0, {1, 0, 0});
            if (!isDug(ix + 1, iz)) wall(x1, z0, 0, 1, z1 - z0, {-1, 0, 0});
            if (!isDug(ix, iz - 1)) wall(x0, z0, 1, 0, x1 - x0, {0, 0, 1});
            if (!isDug(ix, iz + 1)) wall(x0, z1, 1, 0, x1 - x0, {0, 0, -1});
        }
    if (!earthVao_) {
        gl::GenVertexArrays(1, &earthVao_);
        gl::GenBuffers(1, &earthVertices_);
        gl::BindVertexArray(earthVao_);
        gl::BindBuffer(GL_ARRAY_BUFFER, earthVertices_);
        gl::EnableVertexAttribArray(0);
        gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
        gl::EnableVertexAttribArray(1);
        gl::VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), bufferOffset(3 * sizeof(float)));
    }
    gl::BindBuffer(GL_ARRAY_BUFFER, earthVertices_);
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(v.size() * sizeof(float)), v.data(), GL_STATIC_DRAW);
    earthCount_ = static_cast<GLsizei>(v.size() / 6);
}

void CityRenderer::drawEarth(RenderStats& stats) {
    bindTexture(0, earthTexture_);
    earthShader_.set("uEarth", 0);
    gl::BindVertexArray(earthVao_);
    glDrawArrays(GL_TRIANGLES, 0, earthCount_);
    ++stats.drawCalls;
    stats.triangles += static_cast<std::size_t>(earthCount_) / 3;
}

void CityRenderer::drawWater(float seconds, bool underground, RenderStats& stats) {
    bindTexture(0, waterTexture_);
    waterShader_.set("uWaves", 0);
    bindTexture(1, attributeTexture_);
    waterShader_.set("uAttributes", 1);
    waterShader_.set("uCellSize", cellSize_);
    waterShader_.set("uUnderground", underground ? 1 : 0);
    waterShader_.set("uTime", seconds);
    waterShader_.set("uLevel", static_cast<float>(GridMap::kWaterLevel) * GridMap::kHeightUnit);
    waterShader_.set("uSize", Vec2{static_cast<float>(mapWidth_) * cellSize_, static_cast<float>(mapDepth_) * cellSize_});
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl::BindVertexArray(terrainVao_); // the vertices come from gl_VertexID
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
    ++stats.drawCalls;
}

void CityRenderer::cull(const View& view, RenderStats& stats) {
    visible_.clear();
    for (Batch& b : batches_)
        if (b.light) b.instances.clear();
    for (Batch& b : batches_) {
        b.firstVisible = visible_.size();
        b.visible = 0;
        if (!b.mesh || !(b.agents ? view.agents : view.objects)) continue;
        if (b.light) {
            visible_.insert(visible_.end(), b.instances.begin(), b.instances.end());
        } else {
            const bool structural = b.kind == Batch::Kind::Building || b.kind == Batch::Kind::Way;
            const float smallest = b.agents ? view.minimumAgent :
                structural && view.minimumStructural >= 0 ? view.minimumStructural * (b.kind == Batch::Kind::Way ? 0.55f : 1.0f) : view.minimumSize;
            std::vector<Instance>* light = b.lightBatch ? &batches_[b.lightBatch].instances : nullptr;
            if (view.underground && !b.agents && !b.tunnel) continue;
            const float minimumSquared = smallest * smallest;
            const float lightSquared = view.lightDistance * view.lightDistance;
            const Vec3 local = b.mesh->center;
            for (std::size_t index = 0; index < b.instances.size(); ++index) {
                const Instance& i = b.instances[index];
                if (i.y < -1e5f) continue;
                // Underground, of what moves: tunnel pieces and what is clearly below the ground.
                if (view.underground && b.agents && !b.tunnel && i.y > surface(i.x, i.z) - 2) continue;
                Vec3 center;
                float radius;
                if (index < b.staticBounds.size()) {
                    center = b.staticBounds[index].center;
                    radius = b.staticBounds[index].radius;
                } else {
                    const float scale = std::max(1.0f, std::max(i.scaleX, i.scaleZ));
                    const float c = std::cos(i.yaw), sn = std::sin(i.yaw);
                    center = {i.x + local.x * c + local.z * sn, i.y + local.y, i.z - local.x * sn + local.z * c};
                    radius = b.mesh->radius * scale;
                }
                const Vec3 d = view.eye ? center - *view.eye : Vec3{1, 0, 0};
                const float squared = dot(d, d);
                if (radius * radius < minimumSquared * squared || !view.frustum.sphereVisible(center, radius)) continue;
                const bool far = (light || b.hiddenFar) && squared >= lightSquared;
                if (!far) visible_.push_back(i);
                else if (light) light->push_back(i);
            }
        }
        b.visible = visible_.size() - b.firstVisible;
        stats.instances += b.visible;
        stats.triangles += b.visible * b.mesh->triangles;
    }

    gl::BindBuffer(GL_ARRAY_BUFFER, instanceBuffer_);
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(visible_.size() * sizeof(Instance)), visible_.data(), GL_STREAM_DRAW);
}

void CityRenderer::bindInstances(const Batch& b) const {
    gl::BindVertexArray(b.mesh->vao);
    gl::BindBuffer(GL_ARRAY_BUFFER, instanceBuffer_);
    const std::size_t base = b.firstVisible * sizeof(Instance);
    gl::VertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(Instance), bufferOffset(base));
    gl::VertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, sizeof(Instance), bufferOffset(base + offsetof(Instance, scaleX)));
    gl::VertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, sizeof(Instance), bufferOffset(base + offsetof(Instance, red)));
    gl::VertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, sizeof(Instance), bufferOffset(base + offsetof(Instance, overlay)));
    gl::VertexAttribPointer(8, 1, GL_FLOAT, GL_FALSE, sizeof(Instance), bufferOffset(base + offsetof(Instance, lights)));
}

bool CityRenderer::shadowsUsable(const Camera& camera, float needed, const RenderOptions& options) const {
    if (!shadowsValid_ || shadowsObjects_ != options.objects) return false;
    if (shadowsLight_ && !options.lightModels) return false;
    // A tenth of a degree: with half a degree the shadows of a running day
    // jumped every few seconds. A redraw costs a few milliseconds.
    if (dot(shadowSun_, options.light.toSun) < 0.9999985f) return false;
    if (std::abs(shadowBare_ - options.atmosphere.bare) > 0.04f) return false;
    if (shadowsWhole_) return needed * 2.5f > shadowReach_;
    return needed * 2 > shadowReach_ && length(camera.target - shadowCentre_) + needed <= shadowReach_;
}

void CityRenderer::drawCasters(RenderStats& stats) {
    glViewport(0, 0, shadowSize_, shadowSize_);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 2);
    shadowShader_.use();
    shadowShader_.set("uViewProjection", shadowMatrix_);
    shadowShader_.set("uDiffuse", 0);
    shadowShader_.set("uSeason", 0.0f, 0.0f, shadowBare_, 0.0f);
    shadowShader_.set("uSway", 0.0f);
    for (const Batch& b : batches_) {
        if (!b.visible) continue;
        bindInstances(b);
        for (const Part& part : b.parts) {
            if (part.pass != Part::Pass::Opaque) continue;
            if (part.alphaTest) bindTexture(0, part.diffuse);
            shadowShader_.set("uTree", part.seasonalLeaves ? 1 : 0);
            shadowShader_.set("uTinted", part.tinted ? 1 : 0);
            shadowShader_.set("uAlphaTest", part.alphaTest ? 1 : 0);
            shadowShader_.set("uSwapUv", part.swapUv ? 1 : 0);
            gl::DrawElementsInstanced(GL_TRIANGLES, part.count, GL_UNSIGNED_INT, bufferOffset(std::size_t(part.first) * 4), static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
}

GLuint CityRenderer::updateShadows(const Camera& camera, const RenderOptions& options, RenderStats& stats) {
    if (options.shadowSize != shadowSize_) resizeShadows(options.shadowSize);
    if (!mapShadows_.target || !(options.objects || options.agents)) return 0;

    // One map around the point looked at. Further away shadows fade out.
    const float needed = std::clamp(camera.distance * 1.5f, 60.0f, 1200.0f);
    const bool redraw = !shadowsUsable(camera, needed, options);
    if (redraw) {
        const Vec3 city{static_cast<float>(mapWidth_) * cellSize_ / 2, 0, static_cast<float>(mapDepth_) * cellSize_ / 2};
        const float cityReach = length(city);
        // Seen from high up, the whole city at once: it never has to be drawn again.
        shadowsWhole_ = !chunks_.empty() && needed * kShadowMargin > cityReach * 0.7f && needed * 2.5f > cityReach;
        shadowReach_ = shadowsWhole_ ? cityReach : needed * kShadowMargin;
        shadowCentre_ = shadowsWhole_ ? city : camera.target;
        shadowSun_ = options.light.toSun;
        shadowBare_ = options.atmosphere.bare;
        shadowsObjects_ = options.objects;
        shadowsLight_ = options.lightModels && shadowReach_ > 2 * kLightDistance;
        shadowsValid_ = true;
    }
    const float texel = 2 * shadowReach_ / static_cast<float>(shadowSize_);
    if (redraw) {
        const Vec3 up = std::abs(shadowSun_.y) > 0.99f ? Vec3{0, 0, -1} : Vec3{0, 1, 0};
        const Vec3 right = normalize(cross(shadowSun_ * -1.0f, up)), top = cross(right, shadowSun_ * -1.0f);
        // Move by whole texels, or shadows shimmer when the camera moves.
        const auto snap = [&](float v) { return std::round(v / texel) * texel - v; };
        const Vec3 centre = shadowCentre_ + right * snap(dot(shadowCentre_, right)) + top * snap(dot(shadowCentre_, top));
        const float depth = shadowReach_ * 1.5f + 300;
        shadowMatrix_ = Mat4::orthographic(shadowReach_, shadowReach_, 0, 2 * depth) * Mat4::lookAt(centre + shadowSun_ * depth, centre, up);
    }

    View view{Frustum(shadowMatrix_)};
    view.minimumSize = texel * 1.5f;
    if (redraw) {
        view.agents = false;
        view.objects = options.objects;
        view.lightDistance = shadowsLight_ ? 0.0f : 1e9f;
        RenderStats unused;
        cull(view, unused);
        gl::BindFramebuffer(GL_FRAMEBUFFER, mapShadows_.target);
        glClear(GL_DEPTH_BUFFER_BIT);
        drawCasters(stats);
        stats.shadowsRedrawn = true;
    }

    // What moves, unless its shadow would only be a few pixels.
    view.objects = false;
    view.agents = options.agents;
    view.minimumAgent = std::max(view.minimumSize, camera.distance * 0.003f / std::max(1.0f, options.agentDistance));
    RenderStats moving;
    cull(view, moving);
    if (!moving.instances) return mapShadows_.texture;
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, mapShadows_.target);
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, liveShadows_.target);
    gl::BlitFramebuffer(0, 0, shadowSize_, shadowSize_, 0, 0, shadowSize_, shadowSize_, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    gl::BindFramebuffer(GL_FRAMEBUFFER, liveShadows_.target);
    drawCasters(stats);
    return liveShadows_.texture;
}

void CityRenderer::drawObjects(bool translucent, const RenderOptions& options, RenderStats& stats) {
    using Pass = Part::Pass;
    if (translucent) {
        glEnable(GL_BLEND);
        glDepthMask(GL_FALSE);
    }
    objectShader_.set("uDiffuse", 0);
    objectShader_.set("uOcclusion", 1);
    objectShader_.set("uNormal", 2);
    objectShader_.set("uSpecular", 3);
    objectShader_.set("uIllumination", 4);
    objectShader_.set("uWindowMask", 5);
    // Materials frequently share textures. Track bindings for this pass only,
    // since the terrain, UI and texture loader use the same context.
    std::array<GLuint, 6> bound;
    bound.fill(std::numeric_limits<GLuint>::max());
    const auto bind = [&](int unit, GLuint texture) {
        if (bound[unit] == texture) return;
        bindTexture(unit, texture);
        bound[unit] = texture;
    };
    for (int unit = 2; unit <= 5; ++unit) bind(unit, textures_.white().id);
    for (Batch& b : batches_) {
        const auto inPass = [&](const Part& p) {
            if (p.pass == Pass::Additive && options.light.darkness <= 0) return false; // lamps are off
            return (p.pass != Pass::Opaque) == translucent;
        };
        if (!b.visible || std::none_of(b.parts.begin(), b.parts.end(), inPass)) continue;
        bindInstances(b);
        const Atmosphere& a = options.atmosphere;
        using Kind = Batch::Kind;
        objectShader_.set("uSway", b.kind == Kind::Tree ? a.wind : 0.0f);
        const bool windows = a.windows && (b.kind == Kind::Building || b.station);
        const bool road = a.headlights && b.roadVehicle;
        const bool nativeLamps = std::any_of(b.parts.begin(), b.parts.end(), [](const Part& p) { return p.illumination != 0; });
        const bool fixture = a.windows && b.streetLamp && !nativeLamps &&
                             std::none_of(b.parts.begin(), b.parts.end(), [](const Part& p) { return p.pass == Pass::Additive; });
        objectShader_.set("uStreetFixture", fixture ? 1 : 0);
        objectShader_.set("uStation", a.windows && b.station ? 1 : 0);
        if (a.windows && b.station) {
            const Vec3 extent = b.mesh->boundsMax - b.mesh->boundsMin;
            const bool alongX = extent.x >= extent.z;
            objectShader_.set("uStationAxis", alongX ? Vec2{1, 0} : Vec2{0, 1});
            objectShader_.set("uStationLamp", Vec2{std::min(4.0f, (alongX ? extent.z : extent.x) * 0.25f),
                                                      b.mesh->boundsMin.y + std::min(3.8f, std::max(2.5f, extent.y * 0.8f))});
        }
        objectShader_.set("uMonument", a.windows && b.monument ? 1 : 0);
        objectShader_.set("uAmusement", a.windows && b.amusement ? 1 : 0);
        objectShader_.set("uEiffel", b.eiffel && a.landmarkLight > 0 ? 1 : 0);
        if (b.eiffel) {
            objectShader_.set("uLandmarkLight", a.landmarkLight);
            objectShader_.set("uLandmarkBeacon", a.landmarkBeacon ? 1 : 0);
            objectShader_.set("uSparkle", a.sparkle);
            objectShader_.set("uLandmarkTop", b.mesh->boundsMax.y);
        }
        objectShader_.set("uWindowShare", a.windowShare);
        if (fixture) {
            objectShader_.set("uLampAnchor", b.lampAnchor);
            objectShader_.set("uLampRadius", b.lampRadius);
        }
        objectShader_.set("uRoadVehicle", road ? 1 : 0);
        objectShader_.set("uEmergencyVehicle", b.emergencyVehicle ? 1 : 0);
        objectShader_.set("uBeaconRotating", b.rotatingBeacon ? 1 : 0);
        objectShader_.set("uEmissionScale", a.windows || a.headlights ? options.light.darkness : 1.0f);
        if (b.emergencyVehicle || ((road || (a.headlights && b.publicVehicle)) && !nativeLamps)) {
            objectShader_.set("uVehicleMin", b.mesh->boundsMin);
            objectShader_.set("uVehicleMax", b.mesh->boundsMax);
        }
        for (Part& part : b.parts) {
            if (!inPass(part)) continue;
            const int beaconCount = b.emergencyVehicle ? static_cast<int>(part.beaconLenses.size()) : 0;
            objectShader_.set("uBeaconCount", beaconCount);
            for (int n = 0; n < beaconCount; ++n) {
                const BeaconLens& lens = part.beaconLenses[static_cast<std::size_t>(n)];
                const std::string index = "[" + std::to_string(n) + "]";
                objectShader_.set(("uBeaconRects" + index).c_str(), lens.uv[0], lens.uv[1], lens.uv[2], lens.uv[3]);
                objectShader_.set(("uBeaconColors" + index).c_str(), lens.color);
            }
            objectShader_.set("uSnowy", b.kind == Kind::Person || b.kind == Kind::Vehicle ? 0.0f : part.snowRetention);
            if (windows && !part.windowSpecular.empty()) {
                if (!part.windows) {
                    part.windows = textures_.buildingWindows(part.windowSpecular);
                    bound.fill(std::numeric_limits<GLuint>::max());
                }
                part.windowSpecular.clear(); // a failed analysis must not be retried every frame
            }
            if (translucent) {
                glBlendFunc(GL_SRC_ALPHA, part.pass == Pass::Additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
                if (part.pass == Pass::Decal) {
                    glEnable(GL_POLYGON_OFFSET_FILL);
                    glPolygonOffset(-2, -2);
                } else {
                    glDisable(GL_POLYGON_OFFSET_FILL);
                }
            }
            bind(0, part.diffuse);
            bind(1, part.occlusion);
            int maps = 0;
            if (options.surfaceDetail && part.normal) maps |= 1, bind(2, part.normal);
            if (options.surfaceDetail && part.specular) maps |= 2, bind(3, part.specular);
            if (part.illumination) maps |= 4, bind(4, part.illumination);
            const bool glass = windows && part.windows != 0;
            if (glass) bind(5, part.windows);
            const bool vehicleFallback = road && !nativeLamps && part.specular && options.light.darkness > 0;
            const bool cabinFallback = a.headlights && b.publicVehicle && !nativeLamps && part.specular && options.light.darkness > 0;
            if (vehicleFallback || cabinFallback) bind(3, part.specular);
            objectShader_.set("uWindows", glass ? 1 : 0);
            objectShader_.set("uVehicleFallback", vehicleFallback ? 1 : 0);
            objectShader_.set("uCabinFallback", cabinFallback ? 1 : 0);
            objectShader_.set("uMaps", maps);
            objectShader_.set("uGlow", part.pass == Pass::Additive ? 1 : 0);
            objectShader_.set("uAlphaTest", part.alphaTest ? 1 : 0);
            objectShader_.set("uSwapUv", part.swapUv ? 1 : 0);
            objectShader_.set("uOpacity", part.opacity);
            objectShader_.set("uColor", part.color);
            objectShader_.set("uTree", part.seasonalLeaves ? 1 : 0);
            objectShader_.set("uTinted", part.tinted ? 1 : 0);
            gl::DrawElementsInstanced(GL_TRIANGLES, part.count, GL_UNSIGNED_INT, bufferOffset(std::size_t(part.first) * 4), static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

void CityRenderer::drawScene(const Camera& camera, float aspect, float seconds, const RenderOptions& options, GLuint shadowMap, RenderStats& stats) {
    const bool things = options.objects || options.agents;
    updateEmergencyLights(camera, seconds, options);
    const bool shadow = shadowMap != 0;
    const Vec3 sky = options.light.fogColor;
    if (options.atmosphere.windows && options.light.darkness > 0 && !options.underground) updateStreetLights();
    glClearColor(sky.x, sky.y, sky.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (options.atmosphere.sky && !options.underground) drawSky(camera, aspect, seconds, options);
    bindTexture(kShadowUnit, shadowMap);
    glPolygonMode(GL_FRONT_AND_BACK, options.wireframe ? GL_LINE : GL_FILL);

    const Mat4 vp = camera.viewProjection(aspect);
    const Frustum frustum(vp);
    if (options.terrain && !chunks_.empty()) {
        setCommon(terrainShader_, vp, camera, options, shadow);
        terrainShader_.set("uUnderground", options.underground ? 1 : 0);
        drawTerrain(camera, frustum, stats);
        if (options.underground && earthCount_) {
            setCommon(earthShader_, vp, camera, options, false);
            drawEarth(stats);
        }
    }
    if (things) {
        setCommon(objectShader_, vp, camera, options, shadow);
        objectShader_.set("uTime", seconds);
        const Vec3 eye = camera.eye();
        View view{frustum};
        view.eye = &eye;
        view.minimumSize = view.minimumAgent = 0.004f / options.detail; // a few pixels
        if (options.overview && !chunks_.empty()) {
            const float overview = std::clamp((camera.distance - 300.0f) / 1200.0f, 0.0f, 1.0f);
            view.minimumSize = (0.004f + overview * 0.0025f) / options.detail;
            view.minimumAgent = (0.004f + overview * 0.004f) / options.detail;
            view.minimumStructural = 0.0012f / options.detail;
        }
        view.minimumAgent /= std::max(1.0f, options.agentDistance);
        view.objects = options.objects;
        view.agents = options.agents;
        if ((options.lightModels || (options.overview && camera.distance > 500.0f)) && !chunks_.empty())
            view.lightDistance = kLightDistance;
        view.underground = options.underground && !chunks_.empty();
        cull(view, stats);
        drawObjects(false, options, stats);
    }
    if (options.water && !chunks_.empty()) {
        setCommon(waterShader_, vp, camera, options, shadow);
        drawWater(seconds, options.underground, stats);
    }
    if (things) {
        objectShader_.use();
        drawObjects(true, options, stats);
    }
    if (!options.underground) drawPrecipitation(camera, vp, seconds, options, stats);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    gl::BindVertexArray(0);
    gl::ActiveTexture(GL_TEXTURE0);

}

CityRenderer::Batch::Kind CityRenderer::kindOf(const ObjectDef* def) {
    if (!def) return Batch::Kind::Other;
    const std::string& t = def->type;
    if (t == "GRID_ITEM_TREE") return Batch::Kind::Tree;
    if (t == "GRID_ITEM_BUILDING") return Batch::Kind::Building;
    for (const char* way : {"ROAD", "TRACK", "RAMP", "BRIDGE", "STOP", "PATH", "PAVEMENT", "CROSSING"})
        if (t.find(way) != std::string::npos) return Batch::Kind::Way;
    return Batch::Kind::Other;
}

namespace {

/// The camera's axes: where it looks, its right and its up.
struct Axes {
    Vec3 forward, right, up;
};
Axes axesOf(const Camera& camera) {
    Axes a;
    a.forward = normalize(camera.target - camera.eye());
    a.right = normalize(cross(a.forward, {0, 1, 0}));
    a.up = cross(a.right, a.forward);
    return a;
}

} // namespace

void CityRenderer::drawSky(const Camera& camera, float aspect, float seconds, const RenderOptions& options) {
    const Atmosphere& a = options.atmosphere;
    const Axes axes = axesOf(camera);
    const float tanY = std::tan(camera.fovY / 2);
    skyShader_.use();
    skyShader_.set("uFogColor", options.light.fogColor);
    skyShader_.set("uToSun", options.light.toSun);
    skyShader_.set("uSunColor", options.light.sunColor);
    skyShader_.set("uAmbient", options.light.ambient);
    skyShader_.set("uDarkness", options.light.darkness);
    skyShader_.set("uForward", axes.forward);
    skyShader_.set("uRight", axes.right);
    skyShader_.set("uUp", axes.up);
    skyShader_.set("uTan", Vec2{tanY * aspect, tanY});
    skyShader_.set("uZenith", a.zenith);
    skyShader_.set("uClouds", a.clouds);
    skyShader_.set("uRain", std::max(a.rain, a.snow));
    skyShader_.set("uMist", a.mist);
    skyShader_.set("uFlash", a.flash);
    skyShader_.set("uTime", seconds);
    skyShader_.set("uWind", a.wind);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    gl::BindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    gl::BindVertexArray(0);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void CityRenderer::drawPrecipitation(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats) {
    const Atmosphere& a = options.atmosphere;
    const Axes axes = axesOf(camera);
    // A box between the eye and what it looks at, as large as the view is.
    const float box = std::clamp(camera.distance * 1.1f, 40.0f, 420.0f), scale = box / 60;
    const Vec3 centre = camera.eye() + axes.forward * (camera.distance * 0.55f);
    const Vec3 wind = Vec3{1.5f, 0, -1.0f} * (a.wind * 1.2f); // engine.script's windVelocity
    for (const bool snow : {false, true}) {
        const float amount = snow ? a.snow : a.rain;
        if (amount <= 0.01f) continue;
        const int drops = static_cast<int>(static_cast<float>(kFallDrops) * std::min(1.0f, amount));
        setCommon(fallShader_, viewProjection, camera, options, false);
        fallShader_.set("uBoxOrigin", centre - Vec3{box, box, box} * 0.5f);
        fallShader_.set("uBox", box);
        const Vec3 velocity = snow ? Vec3{0, -1.1f, 0} + wind * 0.6f : Vec3{0, -9.5f, 0} * scale + wind * (0.5f * scale);
        fallShader_.set("uVelocity", velocity);
        fallShader_.set("uTime", std::fmod(seconds, 3600.0f));
        fallShader_.set("uSize", snow ? Vec2{0, 0.025f} : Vec2{0.55f * scale, 0.016f * scale});
        fallShader_.set("uSnow", snow ? 1 : 0);
        fallShader_.set("uRight", axes.right);
        fallShader_.set("uUp", axes.up);
        fallShader_.set("uOpacity", snow ? 0.9f : 0.32f + 0.2f * amount);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        gl::BindVertexArray(fallVao_);
        gl::DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, drops);
        ++stats.drawCalls;
        gl::BindVertexArray(0);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
}

GLuint CityRenderer::drawToTexture(const Camera& camera, int textureWidth, int textureHeight, int width, int height, float seconds, const RenderOptions& options) {
    if (textureWidth <= 0 || textureHeight <= 0 || width <= 0 || height <= 0) return 0;
    if (textureWidth != snapWidth_ || textureHeight != snapHeight_) {
        if (snapTarget_) gl::DeleteFramebuffers(1, &snapTarget_);
        if (snapTexture_) glDeleteTextures(1, &snapTexture_);
        if (snapDepth_) gl::DeleteRenderbuffers(1, &snapDepth_);
        snapWidth_ = textureWidth;
        snapHeight_ = textureHeight;
        glGenTextures(1, &snapTexture_);
        glBindTexture(GL_TEXTURE_2D, snapTexture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, textureWidth, textureHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl::GenRenderbuffers(1, &snapDepth_);
        gl::BindRenderbuffer(GL_RENDERBUFFER, snapDepth_);
        gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_DEPTH_COMPONENT24, textureWidth, textureHeight);
        gl::GenFramebuffers(1, &snapTarget_);
        gl::BindFramebuffer(GL_FRAMEBUFFER, snapTarget_);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, snapTexture_, 0);
        gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, snapDepth_);
        if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) log::warning("the picture of a secondary view cannot be drawn");
    }
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    gl::BindFramebuffer(GL_FRAMEBUFFER, snapTarget_);
    // As the game's render targets: the view in the bottom left corner.
    glViewport(0, 0, std::min(width, textureWidth), std::min(height, textureHeight));
    RenderStats stats;
    // The shadows of the main view, kept from its frame (assumed enough: the
    // game draws the secondary view's own).
    drawScene(camera, static_cast<float>(width) / static_cast<float>(height), seconds, options, options.underground ? 0 : lastShadows_, stats);
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    return snapTexture_;
}

std::vector<std::uint32_t> CityRenderer::drawLooseToPixels(const Camera& camera, int width, int height, const RenderOptions& options) {
    std::vector<std::uint32_t> pixels;
    if (width <= 0 || height <= 0) return pixels;
    if (width != shotWidth_ || height != shotHeight_) {
        if (shotTarget_) gl::DeleteFramebuffers(1, &shotTarget_);
        if (shotTexture_) glDeleteTextures(1, &shotTexture_);
        if (shotDepth_) gl::DeleteRenderbuffers(1, &shotDepth_);
        shotWidth_ = width;
        shotHeight_ = height;
        glGenTextures(1, &shotTexture_);
        glBindTexture(GL_TEXTURE_2D, shotTexture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl::GenRenderbuffers(1, &shotDepth_);
        gl::BindRenderbuffer(GL_RENDERBUFFER, shotDepth_);
        gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_DEPTH_COMPONENT24, width, height);
        gl::GenFramebuffers(1, &shotTarget_);
        gl::BindFramebuffer(GL_FRAMEBUFFER, shotTarget_);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shotTexture_, 0);
        gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, shotDepth_);
        if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) log::warning("a picture of a model cannot be drawn");
    }
    gl::BindFramebuffer(GL_FRAMEBUFFER, shotTarget_);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const Mat4 vp = camera.viewProjection(static_cast<float>(width) / static_cast<float>(height));
    setCommon(objectShader_, vp, camera, options, false);
    const Vec3 eye = camera.eye();
    View view{Frustum(vp)};
    view.eye = &eye;
    RenderStats stats;
    cull(view, stats);
    drawObjects(false, options, stats);
    drawObjects(true, options, stats);
    gl::BindVertexArray(0);
    gl::ActiveTexture(GL_TEXTURE0);
    pixels.resize(std::size_t(width) * std::size_t(height));
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_DEPTH_TEST);
    return pixels;
}

RenderStats CityRenderer::draw(const Camera& camera, int width, int height, float seconds, const RenderOptions& options) {
    RenderStats stats;
    if (width <= 0 || height <= 0) return stats;
    // Whoever drew before may have left these on: the interface blends.
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    for (Batch& batch : batches_) {
        if (batch.animation.empty()) continue;
        const float phase = std::fmod(std::max(seconds, 0.0f), batch.animationSeconds) / batch.animationSeconds;
        const auto frame = std::min(static_cast<std::size_t>(phase * batch.animation.size()), batch.animation.size() - 1);
        batch.mesh = batch.animation[frame];
    }
    // Underground the sun does not reach: no shadows (assumed).
    const GLuint shadowMap = options.underground ? 0 : updateShadows(camera, options, stats);
    if (options.underground && !chunks_.empty()) updateDug();

    const int w = std::max(1, static_cast<int>(std::lround(static_cast<float>(width) * options.scale)));
    const int h = std::max(1, static_cast<int>(std::lround(static_cast<float>(height) * options.scale)));
    resizeTarget(w, h, options.samples);
    gl::BindFramebuffer(GL_FRAMEBUFFER, target_);
    if (target_) glViewport(0, 0, w, h);
    else glViewport(0, 0, width, height);
    lastShadows_ = shadowMap;
    drawScene(camera, static_cast<float>(width) / static_cast<float>(height), seconds, options, shadowMap, stats);

    if (target_) {
        if (resolved_) {
            gl::BindFramebuffer(GL_READ_FRAMEBUFFER, target_);
            gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved_);
            gl::BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        gl::BindFramebuffer(GL_READ_FRAMEBUFFER, resolved_ ? resolved_ : target_);
        gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        const bool same = w == width && h == height;
        gl::BlitFramebuffer(0, 0, w, h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, same ? GL_NEAREST : GL_LINEAR);
        gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width, height);
    }
    return stats;
}

} // namespace ocim
