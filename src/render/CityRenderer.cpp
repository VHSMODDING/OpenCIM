// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/CityRenderer.h"
#include "render/ClassicHeadlamps.h"
#include "render/AtmosphericSky.h"
#include "render/WaterWaves.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"
#include "formats/Skeleton.h"
#include "game/Foundation.h"
#include "game/WalkCycle.h"

#include <cstddef>
#include <cmath>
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

bool cathedralModel(const std::string& identity) {
    return identity.find("/church/church") != std::string::npos ||
           identity.find("cathedral") != std::string::npos ||
           identity.find("notre") != std::string::npos || identity.find("st_isaacs") != std::string::npos;
}

bool boatModel(const std::string& identity) {
    return identity.find("ship") != std::string::npos || identity.find("boat") != std::string::npos ||
           identity.find("/tug-") != std::string::npos;
}

bool worldCabinModel(const std::string& path) {
    const std::string identity = toLower(path);
    return identity.find("/vehicles/") != std::string::npos &&
           (identity.find("passenger-carriage") != std::string::npos || identity.find("el-train") != std::string::npos ||
            identity.find("aircraft") != std::string::npos || boatModel(identity));
}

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
uniform bool uHdr; // the original's linear light, finished by the bloom pass
uniform float uWet;       // wetness of the ground, 0 to 1
uniform float uSurfaceRain, uWeatherTime;
uniform mat4 uShadowMatrix;
uniform sampler2DShadow uShadowMap;
uniform bool uShadows;
uniform sampler2D uStreetLightMap;
uniform bool uStreetLights;
uniform float uStreetLightCell;
uniform int uEmergencyLightCount;
uniform vec4 uEmergencyLightPosition[6]; // world position, range
uniform vec3 uEmergencyLightColor[6];
uniform int uArcGroundCount;
uniform vec4 uArcGroundOrigin[4]; // world origin and placement yaw
uniform vec2 uArcGroundScale[4];

// Diffuse light reflected by the Arc reaches its paved forecourt. Preserve
// the pavement texture and darken the immediate contact with each pier;
// neither a black void nor isolated luminous discs should surround its feet.
vec3 arcGroundLighting(vec3 position, vec3 normal, out float contact) {
    vec3 result = vec3(0.0);
    contact = 1.0;
    float ground = smoothstep(0.45, 0.90, normal.y);
    if (ground <= 0.0) return result;
    for (int i = 0; i < uArcGroundCount; ++i) {
        vec3 delta = position - uArcGroundOrigin[i].xyz;
        float plane = 1.0 - smoothstep(0.15, 1.0, abs(delta.y));
        if (plane <= 0.0) continue;
        float c = cos(uArcGroundOrigin[i].w), s = sin(uArcGroundOrigin[i].w);
        vec2 p = vec2(delta.x * c - delta.z * s, delta.x * s + delta.z * c) / uArcGroundScale[i];
        vec2 outside = max(abs(p) - vec2(25.0, 13.0), vec2(0.0));
        float d = length(outside);
        float spill = (1.0 - smoothstep(30.0, 55.0, d)) / (1.0 + d * d / 400.0);
        result += vec3(1.0, 0.90, 0.76) * (0.16 * spill * plane * ground);
        // Four rectangular piers separated by the two crossing passages.
        vec2 q = abs(abs(p) - vec2(17.5, 9.0)) - vec2(7.5, 4.0);
        float edge = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0);
        float shadow = 0.70 * exp(-max(edge, 0.0) * 1.4);
        contact = min(contact, 1.0 - shadow * plane * ground);
    }
    return result;
}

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

// A spatial field of four nearby light sources, built once from placed lamps.
// Lighting is evaluated in world space against the actual surface normal.
vec3 streetLighting(vec3 position, vec3 normal) {
    float contact;
    vec3 result = arcGroundLighting(position, normal, contact);
    if (!uStreetLights) return result * contact * uDarkness;
    ivec2 size = textureSize(uStreetLightMap, 0);
    int width = size.x / 8; // four positions, then their colour and intensity
    ivec2 cell = ivec2(floor(position.xz / uStreetLightCell));
    if (any(lessThan(cell, ivec2(0))) || cell.x >= width || cell.y >= size.y) return result * contact * uDarkness;
    for (int i = 0; i < 4; ++i) {
        vec4 lamp = texelFetch(uStreetLightMap, cell + ivec2(i * width, 0), 0);
        float radius = abs(lamp.w);
        if (radius < 0.1) continue;
        vec3 delta = lamp.xyz - position;
        float distance = length(delta);
        vec3 direction = delta / max(distance, 0.1);
        // A broad downward beam with a continuous penumbra and a soft range
        // cutoff; no hard-edged disc at the boundary of the pool.
        float edge = max(0.0, 1.0 - pow(distance / radius, 4.0));
        float falloff = edge * edge * 1.65 / (1.0 + distance * distance * 0.045);
        float down = smoothstep(0.05, 0.72, direction.y);
        vec4 energy = texelFetch(uStreetLightMap, cell + ivec2((i + 4) * width, 0), 0);
        vec3 colour = energy.rgb * energy.a;
        result += colour * falloff * down * max(dot(normal, direction), 0.0);
        // Wet roads catch an elongated reflection below each real source.
        vec3 view = normalize(uEye - position);
        vec3 halfway = normalize(direction + view);
        float sheen = pow(max(dot(normal, halfway), 0.0), 48.0);
        result += colour * sheen * falloff * down * uWet * 2.4 * smoothstep(0.4, 0.9, normal.y);
    }
    return result * contact * uDarkness;
}

// Dark painted metal still reflects station lamps. Its specular reflection
// must not be multiplied by the almost-black diffuse paint, as a diffuse
// light is; otherwise steam engines disappear beside brightly lit platforms.
vec3 streetReflection(vec3 position, vec3 normal, vec3 view) {
    if (!uStreetLights || uDarkness <= 0.0) return vec3(0.0);
    ivec2 size = textureSize(uStreetLightMap, 0);
    int width = size.x / 8;
    ivec2 cell = ivec2(floor(position.xz / uStreetLightCell));
    if (any(lessThan(cell, ivec2(0))) || cell.x >= width || cell.y >= size.y) return vec3(0.0);
    vec3 result = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        vec4 lamp = texelFetch(uStreetLightMap, cell + ivec2(i * width, 0), 0);
        float radius = abs(lamp.w);
        if (radius < 0.1) continue;
        vec3 delta = lamp.xyz - position;
        float distance = length(delta);
        vec3 direction = delta / max(distance, 0.1);
        float edge = max(0.0, 1.0 - pow(distance / radius, 4.0));
        float falloff = edge * edge * 1.65 / (1.0 + distance * distance * 0.045);
        vec4 energy = texelFetch(uStreetLightMap, cell + ivec2((i + 4) * width, 0), 0);
        float down = smoothstep(0.05, 0.72, direction.y);
        float facing = max(dot(normal, direction), 0.0);
        float sheen = pow(max(dot(normal, normalize(direction + view)), 0.0), 24.0);
        result += energy.rgb * energy.a * falloff * down * facing * sheen;
    }
    return result * uDarkness;
}

// Share of the sun that reaches a point.
float sunlight(vec3 position, vec3 normal) {
    if (!uShadows) return 1.0;
    float slope = 1.0 - max(dot(normal, uToSun), 0.0);
    vec3 p = (uShadowMatrix * vec4(position + normal * (0.05 + 0.25 * slope), 1.0)).xyz;
    if (any(greaterThan(abs(p), vec3(1.0)))) return 1.0;
    vec2 edge = vec2(1.0) - smoothstep(vec2(0.9), vec2(1.0), abs(p.xy));
    p = p * 0.5 + 0.5;
    vec2 texel = 1.0 / vec2(textureSize(uShadowMap, 0));
    // Each read blends four texels: four reads soften over about 3 x 3 of them.
    float sum = 0.0;
    for (int i = 0; i < 4; ++i)
        sum += textureLod(uShadowMap, vec3(p.xy + (vec2(i & 1, i >> 1) * 1.5 - 0.75) * texel, p.z), 0.0);
    return mix(1.0, sum / 4.0, edge.x * edge.y);
}
// The assets are display-encoded textures, not linear reflectance. Applying
// linear light directly to those bytes crushed dark roads and clipped pale
// facades. Encoding the illumination is equivalent to decoding the albedo,
// lighting it in linear space, then encoding the diffuse result (gamma 2.2).
vec3 shade(vec3 albedo, vec3 normal, float occlusion, float sun, vec3 localLight, bool vehicleTexture) {
    float skyFacing = clamp(normal.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 sky = uAmbient * mix(0.70, 1.12, skyFacing);
    // Broad indirect daylight also reaches the pavement in building shadows.
    // It follows the sun's energy, so storms and night keep their own mood.
    vec3 bounce = uSunColor * (0.045 * max(uToSun.y, 0.0)) * mix(0.55, 1.0, skyFacing);
    vec3 irradiance = (sky + bounce) * clamp(occlusion, 0.0, 1.0) +
                      uSunColor * (max(dot(normal, uToSun), 0.0) * sun) + localLight;
    // HDR lighting: (ambient + diffuse) * texture, as the game's color.fragment;
    // the exposure comes afterwards, from the bloom pass. As shadow.fragment,
    // a shadow takes 80 % of the sun away; as maps.fragment, the occlusion
    // map darkens the texture itself, under every light.
    if (uHdr) {
        vec3 light = sky + bounce + uSunColor * (max(dot(normal, uToSun), 0.0) * (0.2 + 0.8 * sun));
        vec3 incoming = max(light, vec3(0.0)) * clamp(occlusion, 0.0, 1.0) + localLight;
        if (vehicleTexture && uDarkness > 0.0) {
            // These vehicle atlases already contain dark painted shading.
            // The HDR final pass has no gamma conversion: applying linear
            // night light to their display-encoded pixels crushed the detail.
            // Encode sub-unit illumination, preserving bright lamp energy.
            vec3 encoded = pow(min(incoming, vec3(1.0)), vec3(1.0 / 2.2)) + max(incoming - 1.0, vec3(0.0));
            incoming = mix(incoming, encoded, uDarkness);
        }
        return albedo * incoming;
    }
    return albedo * pow(max(irradiance, vec3(0.0)), vec3(1.0 / 2.2));
}
vec3 shade(vec3 albedo, vec3 normal, float occlusion, float sun, vec3 localLight) {
    return shade(albedo, normal, occlusion, sun, localLight, false);
}
vec3 shade(vec3 albedo, vec3 normal, float occlusion, float sun) {
    return shade(albedo, normal, occlusion, sun, vec3(0.0));
}
// The same highlight shoulder for terrain, roads and buildings preserves
// stone detail and lamp colour instead of hard-clipping channels to white.
vec3 surfaceExposure(vec3 color) {
    if (uHdr) return color; // the final pass clips softly
    float peak = max(color.r, max(color.g, color.b));
    if (peak > 0.80) {
        float exposed = 0.80 + 0.20 * (1.0 - exp(-(peak - 0.80) / 0.20));
        color *= exposed / peak;
    }
    return color;
}
float fogFactor(vec3 position) {
    return uFogStrength * clamp((distance(position, uEye) - uFog.x) / uFog.y, 0.0, 1.0);
}
vec3 applyFog(vec3 color, vec3 position) {
    return mix(surfaceExposure(color), uFogColor, fogFactor(position));
}

// The weather on surfaces (OpenCiM's own, all 0 as the original).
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
// Stable, irregular depressions fill progressively as the ground gets wet.
float puddleCoverage(vec3 position, vec3 normal, float wet) {
    vec2 p = position.xz;
    vec2 warp = vec2(valueNoise(p * 0.11), valueNoise(p * 0.11 + 37.0));
    float basin = valueNoise(p * 0.18 + warp * 1.8) * 0.72 + valueNoise(p * 0.65) * 0.28;
    float level = mix(0.79, 0.43, smoothstep(0.18, 1.0, wet));
    // Blend distant puddles into a wet film instead of drawing a noisy
    // camouflage pattern over every roof in the aerial view.
    float edge = mix(0.07, 0.24, smoothstep(60.0, 280.0, distance(position, uEye)));
    return smoothstep(level - edge, level + edge, basin) *
           smoothstep(0.90, 0.995, normal.y) * smoothstep(0.12, 0.65, wet);
}
// Expanding impact rings have independent lifetimes and positions. Fade tiny
// rings before they become subpixel shimmer in aerial views.
vec2 rainRipples(vec3 position) {
    float detail = 1.0 - smoothstep(35.0, 150.0, distance(position, uEye));
    if (uSurfaceRain <= 0.01 || detail <= 0.0) return vec2(0.0);
    vec2 p = position.xz * 1.4, cell = floor(p), slope = vec2(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 id = cell + vec2(x, y);
            float seed = hash12(id);
            float clock = uWeatherTime * (1.15 + seed * 0.5) + seed * 53.0;
            float cycle = floor(clock), age = fract(clock);
            vec2 centre = id + vec2(hash12(id + cycle + 11.0), hash12(id + cycle + 71.0));
            vec2 delta = p - centre;
            float radius = length(delta);
            float front = radius - age * 0.85;
            float envelope = exp(-front * front * 180.0) * sin(age * 3.14159) * (1.0 - age);
            slope += delta / max(radius, 0.01) * cos(front * 38.0) * envelope;
        }
    }
    return slope * (0.055 * uSurfaceRain * detail);
}
vec3 wetShine(vec3 position, vec3 normal, float wet) {
    if (wet <= 0.0) return vec3(0.0);
    float up = smoothstep(0.75, 0.97, normal.y);
    if (up <= 0.0) return vec3(0.0);
    float puddle = puddleCoverage(position, normal, wet);
    vec2 slope = rainRipples(position) * puddle;
    vec3 n = normalize(normal + vec3(slope.x, 0.0, slope.y));
    vec3 view = normalize(uEye - position);
    vec3 reflected = reflect(-view, n);
    float fresnel = 0.025 + 0.975 * pow(1.0 - max(dot(view, n), 0.0), 5.0);
    // A sky approximation: cooler overhead, grey towards the horizon, with
    // broad moving cloud variation. No extra scene pass or mirrored geometry.
    float cloud = valueNoise(reflected.xz / (abs(reflected.y) + 0.3) * 2.5 + uWeatherTime * vec2(0.008, 0.005));
    vec3 sky = mix(uFogColor, uAmbient * vec3(0.72, 0.85, 1.08), smoothstep(0.0, 0.8, reflected.y));
    sky *= 0.82 + cloud * 0.30;
    float glint = pow(max(dot(reflected, uToSun), 0.0), mix(48.0, 180.0, puddle));
    return (sky * fresnel * mix(0.12, 0.80, puddle) +
            uSunColor * glint * (0.15 + puddle * 0.85)) * wet * up;
}
// The wet ground, after the weather mod of Pfahli's OpenCiM (GPL-3.0-or-later,
// port/data/mods/weather/shaders/wet.glsl): a uniform water film that darkens
// the ground a little and makes it a touch more saturated; puddles in the
// gutter along the kerb first, a few in the lanes and on pavements, never
// across a kerb; still water with the grey sky in it and rain ripples; and
// never brighter than the dry ground, but in a lightning flash.
uniform sampler2D uSurfaceMap; // baked distances to the kerb (see kSurfaceBakeFragment)
uniform mat4 uSurfaceMatrix;
uniform bool uSurfaceMapOn;
uniform float uPuddles, uHeavy, uFlash;
float wHash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}
float wNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(wHash(i), wHash(i + vec2(1.0, 0.0)), u.x), mix(wHash(i + vec2(0.0, 1.0)), wHash(i + vec2(1.0, 1.0)), u.x), u.y);
}
float wFbm(vec2 p) {
    return 0.6 * wNoise(p) + 0.28 * wNoise(p * 2.7 + 17.1) + 0.12 * wNoise(p * 6.3 + 3.7);
}
vec2 wRipples(vec2 p, float t) {
    vec2 sum = vec2(0.0);
    for (int k = 0; k < 2; ++k) {
        vec2 q = p / 0.9 + float(k) * vec2(0.5, 0.37);
        vec2 cell = floor(q), f = fract(q);
        float h = wHash(cell + float(k) * 7.3);
        vec2 centre = vec2(0.3) + 0.4 * vec2(h, wHash(cell + 3.1));
        float phase = fract(t * (0.8 + 0.5 * h) + h * 7.0);
        vec2 d = f - centre;
        float r = length(d), ring = phase * 0.3;
        float x = (r - ring) * 30.0;
        float wave = abs(x) < 3.1416 ? sin(x) * (1.0 - phase) : 0.0;
        sum += (r > 1e-3 ? d / r : vec2(0.0)) * wave;
    }
    return sum;
}
// Distances to the edge of the way, from the baked surface map: to any other
// surface, to a lower one (for a pavement: the road), to a higher one (for a
// road: the pavement).
void wEdges(vec2 p, int own, out float dEdge, out float dLow, out float dHigh) {
    dEdge = 9.0; dLow = 9.0; dHigh = 9.0;
    if (!uSurfaceMapOn) return;
    vec2 uv = (uSurfaceMatrix * vec4(p.x, 0.0, p.y, 1.0)).xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
    vec4 e = texture(uSurfaceMap, uv) * 2.5;
    dEdge = e.g > 2.45 ? 9.0 : e.g;
    if (own == 4) dHigh = e.a > 2.45 ? 9.0 : e.a;
    else dLow = e.b > 2.45 ? 9.0 : e.b;
}
// The noise level above which a share of the ground is under water.
float wLevel(float share) {
    float c = clamp(share, 0.0005, 0.9995);
    return 0.5 + 0.13 * 4.91 * (pow(1.0 - c, 0.14) - pow(c, 0.14));
}
// `c`: the lit colour of the ground; `cls` its class (4 road, 3 pavement or
// square, 1 grass). uWet is the film, uPuddles the standing water.
vec3 wetGround(vec3 c, vec3 pos, vec3 normal, int cls) {
    if (uWet + uPuddles <= 0.001 || cls <= 0) return c;
    vec3 dry = c;
    float wet = clamp(uWet, 0.0, 1.0);
    if (cls == 1 || cls == 2) return c * (1.0 - 0.03 * wet);
    float green = smoothstep(0.015, 0.06, c.g - max(c.r, c.b));
    float hard = 1.0 - green;
    float up = smoothstep(0.85, 0.97, normal.y);
    bool road = cls == 4;
    vec3 toEye = uEye - pos;
    float dist = length(toEye);
    vec3 view = -toEye / max(dist, 0.001);
    float dEdge = 9.0, dLow = 9.0, dHigh = 9.0;
    if (dist < 400.0) wEdges(pos.xz, cls, dEdge, dLow, dHigh);
    float gutter = road ? 1.0 - smoothstep(0.5, 1.6, dHigh) : 0.0;
    float k = road ? wet : pow(wet, 1.5); // pavements dry sooner
    float lum = dot(c, vec3(0.3, 0.59, 0.11));
    c = mix(vec3(lum), c, 1.0 + 0.15 * k * hard);
    c *= 1.0 - (0.03 * green + 0.09 * hard) * k;
    float sheen = smoothstep(0.2, 1.0, uPuddles);
    float f0 = 0.04 + 0.96 * pow(1.0 - max(dot(-view, normal), 0.0), 5.0);
    c *= 1.0 + 0.8 * f0 * sheen * up * hard * k;
    float light = 1.0 + 2.5 * uFlash;
    // Puddles fade out by 400 m, where they are a few pixels (OpenCiM's own,
    // to keep the cost down from high up).
    float pud = uPuddles * (1.0 - smoothstep(300.0, 400.0, dist));
    if (pud > 0.001) {
        float share = road ? mix(0.05 * pud * pud, 0.45 * sqrt(pud), gutter) : 0.035 * pud * pud;
        share *= (1.0 + 0.3 * uHeavy) * up * hard;
        vec2 seed = road ? vec2(0.0) : vec2(53.7, 91.3) + float(cls) * vec2(11.0, 7.0);
        float n = wFbm(pos.xz * (road ? 0.6 : 0.8) + seed);
        float level = wLevel(share);
        float p = share > 0.001 ? smoothstep(level, level + 0.035, n) * smoothstep(0.15, 0.45, dEdge) * (road ? 1.0 : smoothstep(0.5, 1.0, dLow)) : 0.0;
        if (p > 0.0) {
            vec3 nrm = vec3(0.0, 1.0, 0.0);
            float ripple = uSurfaceRain * clamp(1.0 - dist / 300.0, 0.0, 1.0);
            if (ripple > 0.01) {
                vec2 slope = wRipples(pos.xz, uWeatherTime) * 0.25 * ripple * (1.0 + 0.6 * uHeavy);
                nrm = normalize(vec3(slope.x, 1.0, slope.y));
            }
            vec3 rr = reflect(view, nrm);
            float fr = 0.08 + 0.92 * pow(1.0 - max(dot(-view, nrm), 0.0), 5.0);
            // The sky in it: our sky's gradient, mostly the grey of the rain.
            vec3 sky = mix(uFogColor, uAmbient * vec3(0.72, 0.85, 1.08), smoothstep(0.0, 0.8, rr.y));
            vec3 refl = mix(sky, uFogColor, 0.7) * 0.75 * light;
            vec3 water = mix(c * 0.45, refl, clamp(0.3 + fr, 0.0, 0.85));
            water = min(water, c * 1.1);
            water = max(water, c * 0.62);
            c = mix(c, water, p);
        }
    }
    return min(c, dry * (1.0 + 2.0 * uFlash));
}
vec3 wetLook(vec3 albedo, vec3 position, vec3 normal, float wet) {
    float puddle = wet > 0.0 ? puddleCoverage(position, normal, wet) : 0.0;
    return albedo * (1.0 - wet * mix(0.10, 0.26, smoothstep(0.6, 0.95, normal.y))) * (1.0 - puddle * 0.06);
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
layout(location = 9) in vec4 aVertexColour;
out vec3 vPosition;
out vec3 vNormal;
out vec3 vLocal;
out vec3 vCharacterColour;
out vec3 vLocalNormal;
out vec2 vUv;
out vec2 vUv2;
out float vSignAnimation;
flat out vec3 vTint;
flat out vec4 vOverlay;
flat out vec3 vOrigin;
flat out float vLights;
uniform float uTime;
uniform bool uRotors;
uniform vec4 uHub0, uHub1;
uniform vec3 uAxis0, uAxis1;
vec3 aroundAxis(vec3 v, vec3 axis, float c, float s) {
    return v*c + cross(axis, v)*s + axis*dot(axis, v)*(1.0-c);
}
uniform float uSway; // trees: 1 sways them as the original's trees.shader, more in a storm
void main() {
    vTint = iTint;
    vOverlay = iOverlay;
    vOrigin = iPositionYaw.xyz;
    vLights = iLights;
    vLocal = aPosition;
    vCharacterColour = aVertexColour.bgr;
    vLocalNormal = aNormal;
    float c = cos(iPositionYaw.w), s = sin(iPositionYaw.w);
    float cp = cos(iScalePitch.z), sp = sin(iScalePitch.z);
    mat3 turn = mat3(c, 0.0, -s, 0.0, 1.0, 0.0, s, 0.0, c) * mat3(1.0, 0.0, 0.0, 0.0, cp, sp, 0.0, -sp, cp);
    vec3 pos = aPosition;
    if (uRotors) {
        bool second = aVertexColour.r > 0.5;
        vec4 hub = second ? uHub1 : uHub0;
        vec3 axis = second ? uAxis1 : uAxis0;
        float angle = hub.w * uTime;
        float co = cos(angle), si = sin(angle);
        pos = hub.xyz + aroundAxis(pos - hub.xyz, axis, co, si);
        vLocal = pos;
        vLocalNormal = aroundAxis(aNormal, axis, co, si);
    }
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
    vNormal = turn * vLocalNormal;
    vUv = aUv;
    vUv2 = aUv2;
    vSignAnimation = 1.0 - aVertexColour.r;
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";

constexpr const char* kObjectFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
in vec3 vLocal;
in vec3 vCharacterColour;
in vec3 vLocalNormal;
in vec2 vUv;
in vec2 vUv2;
in float vSignAnimation;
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
uniform sampler2D uSignMask;
uniform sampler2D uPaintMask;
uniform bool uPaintInNormal;
uniform int uSignStyle; // 1 animated board, 2 marquee, 3 warm restaurant tubes
uniform float uSignFrameRate;
uniform int uMaps; // 1: normal, 2: specular, 4: illumination
uniform bool uGlow;
uniform bool uAlphaTest;
uniform bool uTinted;
uniform bool uSwapUv;
uniform float uOpacity;
uniform vec3 uColor;
uniform bool uTree;     // the leaves follow the seasons
uniform bool uWinterCanopy;
uniform float uSnowy;   // how much snow it takes: 1 buildings, less on ways
uniform int uSurfaceClass; // of a way: 4 roadway, 3 sidewalk, 1 grass verge; 0 others
uniform bool uBuildingSurface;
uniform bool uWindows;  // actual glass islands, derived from the specular map
uniform bool uRoadVehicle;
uniform bool uTransitVehicle;
uniform vec4 uHeadlampUv;
uniform vec4 uHeadlampUv2;
uniform vec4 uClassicHeadlamps; // abs(x), y, z, radius of the mirrored round lenses
uniform bool uSteamCabin;
uniform vec4 uSteamCabinWindows[3];
uniform bool uVehicleSurface;
uniform bool uEmergencyVehicle;
uniform bool uVintageFireEngine;
uniform int uBeaconCount;
uniform vec4 uBeaconRects[8];
uniform vec3 uBeaconColors[8];
uniform bool uBeaconRotating;
uniform float uTime;
uniform bool uVehicleFallback;
uniform bool uCabinFallback;
uniform int uCabinKind;
uniform bool uStreetFixture;
uniform bool uDoubleLamp;
uniform vec3 uLampAnchorSecond;
uniform vec3 uLampAnchor;
uniform float uLampRadius;
uniform float uEmissionScale;
uniform bool uCathedral;
uniform bool uNotreDame;
uniform bool uStation;
uniform vec2 uStationAxis;
uniform vec2 uStationLamp; // offset from the track and height above the platform
uniform bool uMonument;
uniform bool uArc;
uniform bool uLouvrePyramid;
uniform bool uBigBenClock;
uniform bool uAmusement;
uniform bool uEiffel;        // the Eiffel Tower, lit at night as the real one
uniform int uLandmark;       // LandmarkModel: 2 Westminster, 3 Buckingham, 4 Tower Bridge
uniform int uProjectorCount;
uniform vec4 uProjectorPosition[32]; // local source, finite range
uniform mat4 uProjectorMatrix[32];
uniform vec3 uProjectorColour[32], uProjectorFestive[32];
uniform sampler2DShadow uProjectorShadows;
uniform int uLandmarkLight;  // 1 floodlights, 2 golden lighting
uniform bool uNewYear;
uniform float uLandmarkTop;  // height of the model
uniform float uWindowShare;  // share of windows lit at night
uniform float uWindowParty, uWindowNight;
uniform bool uResidential;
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
// Projectors sit around the legs and below the decks, pointing up through
// the ironwork. Local point/cone lighting preserves the material, the surface
// normals and the occlusion instead of adding a uniform gold emission.
vec3 eiffelFloodlights(vec3 position, vec3 normal) {
    vec3 result = vec3(0.0);
    float top = max(uLandmarkTop, 1.0);
    for (int level = 0; level < 12; ++level) {
        float h = 0.012 + float(level) * 0.075;
        float width = top * (0.0145 + 0.18 * pow(1.0 - h, 3.0));
        float above = min(0.91, h + 0.15);
        float targetWidth = top * (0.0145 + 0.18 * pow(1.0 - above, 3.0));
        vec3 colour = mix(vec3(1.0, 0.77, 0.25), vec3(1.0, 0.94, 0.44), h);
        if (uNewYear) colour = mix(vec3(1.0, 0.085, 0.40), vec3(0.50, 0.16, 1.0), float(level & 1));
        for (int corner = 0; corner < 4; ++corner) {
            vec2 side = vec2((corner & 1) == 0 ? -1.0 : 1.0, (corner & 2) == 0 ? -1.0 : 1.0);
            vec3 source = vec3(side.x * (width + top * 0.012), top * h, side.y * (width + top * 0.012));
            vec3 target = vec3(side.x * targetWidth, above * top, side.y * targetWidth);
            vec3 delta = position - source;
            float d = length(delta);
            vec3 ray = delta / max(d, 0.1);
            float cone = smoothstep(0.48, 0.90, dot(ray, normalize(target - source)));
            // A little spill below each projector lights the deck it stands
            // on; the main shaft remains directed up the structure.
            cone = max(cone, 0.12 * (1.0 - smoothstep(top * 0.025, top * 0.07, d)));
            float scale = top * 0.065;
            float falloff = scale * scale / (scale * scale + d * d);
            falloff *= 1.0 - smoothstep(top * 0.22, top * 0.43, d);
            float diffuse = max(dot(normal, -ray), 0.0);
            result += colour * cone * falloff * sqrt(diffuse) * 3.8;
        }
    }
    return result;
}

// Local projector shadow maps are rendered once from the actual landmark mesh.
// Each fixture has its own position, aim, beam width and colour: neighbouring
// walls and cornices occlude it instead of inheriting a facade-wide tint.
vec3 landmarkFloodlights(vec3 position, vec3 normal) {
    vec3 result = vec3(0.0);
    for (int i = 0; i < uProjectorCount; ++i) {
        vec3 delta = uProjectorPosition[i].xyz - position;
        float d = length(delta);
        float range = uProjectorPosition[i].w;
        if (d >= range) continue;
        float incidence = max(dot(normal, delta / max(d, 0.1)), 0.0);
        if (incidence <= 0.0) continue;
        vec4 clip = uProjectorMatrix[i] * vec4(position + normal * 0.035, 1.0);
        if (clip.w <= 0.0) continue;
        vec3 p = clip.xyz / clip.w;
        float radius = length(p.xy);
        if (radius >= 1.0 || abs(p.z) >= 1.0) continue;
        float beam = 1.0 - smoothstep(0.36, 1.0, radius);
        vec2 tile = vec2(float(i % 8), float(i / 8));
        vec2 uv = (tile + clamp(p.xy * 0.5 + 0.5, vec2(0.002), vec2(0.998))) / vec2(8.0, 4.0);
        float shadowDepth = p.z * 0.5 + 0.5 - 0.00025;
        float visibility = 0.0;
        if (uArc) {
            // Ground floodlights have a finite aperture. A small penumbra
            // keeps the sculpture shadows from looking like black cutouts.
            vec2 texel = 1.0 / vec2(textureSize(uProjectorShadows, 0));
            vec2 lo = (tile + vec2(0.002)) / vec2(8.0, 4.0);
            vec2 hi = (tile + vec2(0.998)) / vec2(8.0, 4.0);
            for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x)
                visibility += texture(uProjectorShadows, vec3(clamp(uv + vec2(x, y) * texel * 1.25, lo, hi), shadowDepth)) / 9.0;
            // A little interreflection from the lit stone remains in the
            // penumbra, while the direct light keeps the sculptural relief.
            visibility = 0.08 + 0.92 * visibility;
        } else visibility = texture(uProjectorShadows, vec3(uv, shadowDepth));
        float attenuation = 1.0 / (1.0 + d * d / (range * range * 0.10));
        attenuation *= 1.0 - smoothstep(range * 0.65, range, d);
        vec3 colour = uNewYear && uLandmark == 2 ? uProjectorFestive[i] : uProjectorColour[i];
        result += colour * beam * visibility * incidence * attenuation * 2.0;
    }
    return result;
}

// Each placed sign has one phase, independent of the camera and UV seams.
// Slow pulses and chasing sections keep lettering readable between changes.
vec3 neonEmission(vec3 colour, vec2 uv) {
    float seed = hash12(vOrigin.xz + vec2(float(uSignStyle) * 17.7, 31.9));
    float clock = uTime + seed * 37.0;
    float pulse = 0.76 + 0.24 * sin(clock * (0.85 + seed * 0.45));
    float level = pulse;
    if (uSignStyle == 2) {
        float chase = 0.5 + 0.5 * sin(uv.x * 105.0 + uv.y * 31.0 - clock * 3.0);
        level = 0.55 + 0.65 * smoothstep(0.25, 0.75, chase);
        colour *= vec3(1.0, 0.82, 0.48);
    } else if (uSignStyle == 3) {
        // An occasional soft dip like a neon transformer, not a strobe.
        float dip = 1.0 - smoothstep(0.06, 0.28, abs(mod(clock, 11.0) - 0.3));
        level = (0.88 + 0.12 * sin(clock * 1.1)) * (1.0 - 0.5 * dip);
        colour *= vec3(1.0, 0.68, 0.34);
    } else {
        float cycle = mod(clock, 7.0 + seed * 4.0);
        float dim = smoothstep(0.0, 0.35, cycle) * (1.0 - smoothstep(5.8, 6.3, cycle));
        level *= mix(0.28, 1.0, dim);
    }
    if (uSignFrameRate > 0.0) level = 0.92 + 0.08 * sin(clock * 0.7);
    return colour * (uDarkness * level * 1.20);
}

void main() {
    vec2 uv = uSwapUv ? vUv2 : vUv;
    // Tokyo's alter-anim-ad.vertex uses red vertex colour to keep the
    // frame stationary while stepping through four authored atlas rows.
    if (uSignFrameRate > 0.0) uv.y += mod(floor(uTime * uSignFrameRate), 4.0) * 0.25 * vSignAnimation;
    vec4 texel = texture(uDiffuse, uv);
    vec4 color = texel * vec4(uColor, 1.0);
    // Restore some colour and local contrast to the original facade textures.
    if (uBuildingSurface) {
        float grey = dot(color.rgb, vec3(0.299, 0.587, 0.114));
        color.rgb = clamp(mix(vec3(grey), color.rgb, 1.10) * 1.035, 0.0, 1.0);
    }
    if (uAlphaTest && color.a < 0.5) discard;
    bool leaf = uTree && uTinted && isLeaf(texel.rgb, uv);
    // Winter: most leaves have fallen, the branches show.
    if (leaf && !uWinterCanopy && uSeason.z > 0.0 && hash12(floor(fract(uv) * 512.0)) < uSeason.z) discard;
    bool marked = vTint.r > 2.0;
    float paint = uPaintInNormal && !marked ? texture(uPaintMask, uv).a : color.a;
    if (uTinted) {
        if (vOverlay.r < -0.5 && !marked) {
            float shade = dot(color.rgb, vec3(0.299, 0.587, 0.114));
            color.rgb = mix(color.rgb, shade * vTint, paint);
        } else {
            color.rgb *= mix(vec3(1.0), marked ? vTint - vec3(4.0, 0.0, 0.0) : vTint, paint);
        }
    }
    if (leaf) {
        float tree = hash12(vOrigin.xz);
        float turned = clamp(uSeason.y * 1.6 - tree * 0.6, 0.0, 1.0);
        vec3 autumn = mix(mix(vec3(0.98, 0.70, 0.16), vec3(0.95, 0.42, 0.10), fract(tree * 7.13)), vec3(0.75, 0.16, 0.07), step(0.8, fract(tree * 3.7)));
        color.rgb = mix(color.rgb, autumn * (0.25 + 1.2 * texel.g), turned);
        color.rgb = mix(color.rgb, color.rgb * vec3(1.02, 1.22, 0.78), uSeason.x * 0.6);
        if (uWinterCanopy) color.rgb = mix(color.rgb, color.rgb * vec3(0.78, 0.80, 0.72), uSeason.z * 0.45);
    }
    vec3 flatNormal = normalize(gl_FrontFacing ? vNormal : -vNormal);
    vec3 emission = (uMaps & 4) != 0 ? texture(uIllumination, uv).rgb : vec3(0.0);
    vec3 beacon = vec3(0.0);
    float beaconFlash = 0.0;
    if (uEmergencyVehicle && vLights >= 16.0) {
        vec3 p = (vLocal - uVehicleMin) / max(uVehicleMax - uVehicleMin, vec3(0.01));
        beacon = warningLens(texel.rgb, emission, uv);
        if (uVintageFireEngine) {
            // The two round lenses above the 1920s engine's windscreen.
            // Spatial masking keeps its shared white headlamp atlas untouched.
            float circle = length(vec2(abs(vLocal.x) - 0.68783, vLocal.y - 2.34647));
            float mask = (1.0 - smoothstep(0.125, 0.137, circle)) *
                (1.0 - smoothstep(0.012, 0.035, abs(vLocal.z + 2.03553))) * step(0.5, -vLocalNormal.z);
            beacon = vec3(1.0, 0.025, 0.008) * mask;
            color.rgb = mix(color.rgb, vec3(0.32, 0.008, 0.004), mask);
        }
        emission *= 1.0 - clamp(max(beacon.r, beacon.b), 0.0, 1.0);
        if (mod(floor(vLights / 8.0), 2.0) > 0.5) {
            float phase = fract(uTime * (uBeaconRotating ? 1.8 : 1.7) + step(0.5, p.x) * 0.5);
            beaconFlash = beaconPulse(phase, uBeaconRotating);
        }
    }
    float glass = 0.0;
    // The pane under this point, unfiltered: grainy glass in green, the
    // middle of the pane in the texture in blue and alpha (buildingWindows).
    vec4 pane = vec4(0.0);
    vec3 stained = vec3(0.0);
    float stationTint = 0.0;
    if (uWindows) {
        vec4 mask = texture(uWindowMask, uv);
        float vertical = 1.0 - smoothstep(0.35, 0.65, abs(flatNormal.y));
        glass = mask.r * vertical;
        if (uCathedral) {
            // The filtered colour already includes coverage at the stone edges.
            stained = mask.gba * vertical;
            color.rgb = color.rgb * (1.0 - 0.32 * glass) + stained * 0.17;
        } else if (uStation) {
            // Green and blue are premultiplied by coverage in the mip chain.
            stationTint = mask.b / max(mask.r, 0.0001);
            float frame = smoothstep(0.18, 0.55, dot(texel.rgb, vec3(0.299, 0.587, 0.114)));
            glass = (mask.r - mask.g * frame * 0.55) * vertical;
        } else {
            ivec2 maskSize = textureSize(uWindowMask, 0);
            pane = texelFetch(uWindowMask, clamp(ivec2(fract(uv) * vec2(maskSize)), ivec2(0), maskSize - 1), 0);
            // Filtered coverage outside an island has no pane ID. Do not let
            // that background choose a different light state around a dark pane.
            glass *= step(0.5, pane.r);
            // Inferred glass can be lighter than the old fixed luminance cutoff.
            // Attenuate frames smoothly instead of cutting holes out of the pane.
            if (pane.g > 0.5) glass *= mix(1.0, 0.45, smoothstep(0.18, 0.55, dot(texel.rgb, vec3(0.299, 0.587, 0.114))));
        }
        // Some night assets include bright interior details in the diffuse
        // image itself. During daylight, subdue those lit panes as glass.
        float interior = smoothstep(0.015, 0.16, max(emission.r, max(emission.g, emission.b)));
        float luminance = dot(color.rgb, vec3(0.299, 0.587, 0.114));
        vec3 dayGlass = vec3(0.28, 0.36, 0.44) * (0.65 + 0.65 * luminance);
        color.rgb = mix(color.rgb, dayGlass, glass * interior * (1.0 - uDarkness) * 0.85);
    }
    vec3 normal = flatNormal;
    // Dedicated crew geometry supplies skin, brass, leather and coat colours.
    if (mod(floor(vLights / 32.0), 2.0) > 0.5) color.rgb = vCharacterColour;
    vec3 localNormal = normalize(gl_FrontFacing ? vLocalNormal : -vLocalNormal);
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
            vec3 la = cross(dFdy(vLocal), localNormal), lb = cross(localNormal, dFdx(vLocal));
            vec3 lt = la * tx.x + lb * ty.x, lbt = la * tx.y + lb * ty.y;
            float ls = max(dot(lt, lt), dot(lbt, lbt));
            if (ls > 0.0) localNormal = normalize(mat3(lt * inversesqrt(ls), -lbt * inversesqrt(ls), localNormal) * vec3(n.xy, max(n.z, 0.2)));
        }
    }
    float sun = sunlight(vPosition, flatNormal);
    vec3 lit;
    if (uGlow) {
        lit = color.rgb * uDarkness;
    } else {
        float snow = snowOn(vPosition, flatNormal, uSnowCover * uSnowy);
        // Ways: the wet ground of the weather mod, on the lit colour below.
        float wet = uSurfaceClass > 0 ? 0.0 : uWet * step(0.01, uSnowy);
        vec3 base = wetLook(color.rgb, vPosition, flatNormal, wet);
        color.rgb = snow > 0.0 ? mix(base, snowMaterial(color.rgb, vPosition), snow) : base;
        vec3 surfaceNormal = snow > 0.0 ? normalize(mix(normal, snowNormal(flatNormal, vPosition), snow)) : normal;
        lit = shade(color.rgb, surfaceNormal, texture(uOcclusion, uSwapUv ? vUv : vUv2).r, sun,
                    streetLighting(vPosition, surfaceNormal), uVehicleSurface);
        lit += (color.rgb * 0.8 + vec3(0.12)) * emergencyLighting(vPosition, flatNormal);
        if ((uMaps & 2) != 0) {
            vec3 halfway = normalize(uToSun + normalize(uEye - vPosition));
            // Broaden highlights that are smaller than a pixel instead of
            // letting a moving car switch between a white glint and darkness.
            vec3 nx = dFdx(normal), ny = dFdy(normal);
            float exponent = uVehicleSurface ? 40.0 / (1.0 + 40.0 * max(dot(nx, nx), dot(ny, ny))) : 40.0;
            float highlight = pow(max(dot(normal, halfway), 0.0), exponent) * (exponent / 40.0);
            lit += texture(uSpecular, uv).rgb * uSunColor * (highlight * sun * 0.6) * (1.0 - snow);
            if (uVehicleSurface && uDarkness > 0.0) {
                vec3 view = normalize(uEye - vPosition);
                vec3 material = texture(uSpecular, uv).rgb;
                vec3 reflected = reflect(-view, normal);
                float sky = mix(0.28, 0.85, smoothstep(-0.15, 0.8, reflected.y));
                // Broad sky reflection reveals curved boilers and tenders;
                // the authored specular atlas keeps coal and dull paint dark.
                float edge = pow(1.0 - max(dot(normal, view), 0.0), 5.0);
                vec3 reflectance = mix(material, vec3(1.0), edge * 0.35);
                lit += reflectance * (uAmbient * sky * uDarkness + streetReflection(vPosition, normal, view));
            }
        }
        if (uSurfaceClass > 0) lit = mix(lit, wetGround(lit, vPosition, flatNormal, uSurfaceClass), 1.0 - snow);
        else if (uSnowy >= 1.0 && wet > 0.0) lit += wetShine(vPosition, flatNormal, wet) * (1.0 - snow) * 0.35;
        if (uVehicleSurface) {
            // Keep reflected light below clipping, preserving the paint hue.
            // Lamps are added afterwards: a bright roof is not a light source.
            float peak = max(lit.r, max(lit.g, lit.b));
            if (peak > 0.65) {
                float exposed = 0.65 + 0.25 * (1.0 - exp(-(peak - 0.65) / 0.25));
                lit *= exposed / peak;
            }
        }
        float sign = 0.0;
        if (uSignStyle > 0 && uDarkness > 0.0)
            sign = texture(uSignMask, uv).r * (1.0 - smoothstep(0.45, 0.85, abs(flatNormal.y)));
        // A pane keeps its identity as the camera moves and at every LOD.
        vec2 room = floor(pane.ba * 255.0 + 0.5);
        vec2 home = floor(vOrigin.xz * 0.37);
        float choice = hash12(home + room * vec2(17.13, 31.7));
        float windowOn = (uStation || uCathedral) ? 1.0 : smoothstep(choice - 0.012, choice + 0.012, uWindowShare);
        // About 0.4% of residential panes, in a few buildings each weekend
        // night. Independent hashes avoid tying parties to occupancy order.
        float party = uResidential ? uWindowParty *
            (1.0 - step(0.08, hash12(home + uWindowNight * 0.137 + 81.2))) *
            (1.0 - step(0.05, hash12(home + room * 9.71 + uWindowNight * 0.173 + 43.8))) : 0.0;
        windowOn = max(windowOn, party);
        float phase = mod(uTime * 0.22 + hash12(home + room + 7.3) * 4.0, 4.0);
        vec3 partyA = phase < 1.0 ? vec3(1.0, 0.06, 0.04) : phase < 2.0 ? vec3(0.66, 0.08, 1.0) :
                      phase < 3.0 ? vec3(1.0, 0.78, 0.08) : vec3(0.08, 1.0, 0.22);
        vec3 partyB = phase < 1.0 ? vec3(0.66, 0.08, 1.0) : phase < 2.0 ? vec3(1.0, 0.78, 0.08) :
                      phase < 3.0 ? vec3(0.08, 1.0, 0.22) : vec3(1.0, 0.06, 0.04);
        vec3 partyColour = mix(partyA, partyB, smoothstep(0.0, 1.0, fract(phase)));
        // Apply the same occupancy to authored residential light maps, while
        // preserving signs and the shading painted into the original panes.
        vec3 interiorEmission = emission;
        if (uResidential && uWindows) {
            vec3 tinted = partyColour * max(emission.r, max(emission.g, emission.b));
            interiorEmission = mix(emission, mix(emission, tinted, party) * windowOn, glass);
        }
        lit += interiorEmission * (1.0 - sign) * uEmissionScale * (uRoadVehicle ? step(0.5, vLights) : 1.0);
        if (sign > 0.0) {
            vec3 signColour = emission;
            if ((uMaps & 4) == 0) {
                float peak = max(texel.r, max(texel.g, texel.b));
                signColour = texel.rgb / max(peak, 0.1);
            }
            lit = mix(lit, neonEmission(signColour, uv), sign);
        }
        lit += beacon * beaconFlash * 2.8;
        if (uWindows && uCathedral) {
            float transmission = smoothstep(0.02, 0.40, dot(texel.rgb, vec3(0.299, 0.587, 0.114)));
            lit += stained * uDarkness * (0.32 + 0.54 * transmission);
        } else if (uWindows && (uMaps & 4) == 0 && uDarkness > 0.0 && glass > 0.0) {
            // The connected pane ID is constant over the entire window.
            // Reconstructing a world-space room from UV derivatives made
            // individual pixels cross room boundaries and split lit panes.
            float lit_ = windowOn;
            vec3 lamp = mix(vec3(1.0, 0.65, 0.29), vec3(0.94, 0.91, 0.77), uStation ? stationTint : hash12(room + 2.7));
            lamp = mix(lamp, partyColour, party);
            // Retain the texture's frame and shading instead of painting solid squares.
            float detail = 0.72 + 0.85 * dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            lit += lamp * glass * lit_ * uDarkness * detail;
        }
        if (uVehicleFallback && vLights > 0.0) {
            // For cars with no native illumination map, light only plausible
            // lens texels on the actual front/rear geometry. No floating halos.
            vec3 p = (vLocal - uVehicleMin) / max(uVehicleMax - uVehicleMin, vec3(0.01));
            float side = uTransitVehicle ? 1.0 : smoothstep(0.22, 0.34, abs(p.x - 0.5));
            float low = smoothstep(0.10, 0.22, p.y) * (1.0 - smoothstep(0.52, 0.71, p.y));
            float front = (1.0 - smoothstep(0.04, 0.20, p.z)) * smoothstep(0.12, 0.65, -vLocalNormal.z);
            float rear = smoothstep(0.80, 0.96, p.z) * smoothstep(0.12, 0.65, vLocalNormal.z);
            vec3 spec = texture(uSpecular, uv).rgb;
            float whiteLens = smoothstep(uTransitVehicle ? 0.20 : 0.32, uTransitVehicle ? 0.50 : 0.67, uTransitVehicle ? min(texel.r, texel.g) : min(texel.r, min(texel.g, texel.b))) * smoothstep(0.28, 0.60, max(spec.r, max(spec.g, spec.b)));
            float redLens = smoothstep(0.12, 0.32, texel.r - max(texel.g, texel.b)) * smoothstep(0.25, 0.55, texel.r);
            float frontOn = mod(vLights, 2.0), rearOn = mod(floor(vLights * 0.5), 2.0);
            // Some tram atlases omit the real lamp lenses from specularity.
            // Their authored lens region takes precedence over colour guesses.
            if (uTransitVehicle && uHeadlampUv.z > 0.0) {
                float lens = length((fract(uv) - uHeadlampUv.xy) / uHeadlampUv.zw);
                whiteLens = 1.0 - smoothstep(0.85, 1.0, lens);
                if (uHeadlampUv2.z > 0.0) {
                    float otherLens = length((fract(uv) - uHeadlampUv2.xy) / uHeadlampUv2.zw);
                    whiteLens = max(whiteLens, 1.0 - smoothstep(0.85, 1.0, otherLens));
                }
            }
            float headlight = low * side * whiteLens * front * (uTransitVehicle ? 3.0 : 1.0);
            if (uClassicHeadlamps.w > 0.0) {
                // The old diffuse/specular atlases shade the lens itself and
                // share bright texels with bumpers and chrome. Light the real
                // glass face uniformly; leave that painted shading out of its
                // emission mask and retain a narrow unlit metal rim.
                vec2 delta = vec2(abs(vLocal.x) - uClassicHeadlamps.x, vLocal.y - uClassicHeadlamps.y);
                float circle = length(delta) / uClassicHeadlamps.w;
                float face = (1.0 - smoothstep(0.012, 0.030, abs(vLocal.z - uClassicHeadlamps.z))) *
                    smoothstep(0.85, 0.98, -vLocalNormal.z);
                float lens = 1.0 - smoothstep(0.90, 0.98, circle);
                float detail = 0.90 + 0.10 * dot(texel.rgb, vec3(0.299, 0.587, 0.114));
                headlight = face * lens * detail * 1.8;
            }
            lit += uDarkness * (vec3(0.95, 0.85, 0.63) * headlight * frontOn +
                vec3(0.80, 0.035, 0.015) * low * side * redLens * rear * rearOn);
        }
        if (uSteamCabin && uDarkness > 0.0 && mod(floor(vLights / 4.0), 2.0) > 0.5) {
            // A restrained firebox glow, with a slow, continuous flicker.
            float phase = hash12(vOrigin.xz + 11.7) * 6.28318;
            float fire = 0.90 + 0.06 * sin(uTime * 2.3 + phase) + 0.04 * sin(uTime * 4.1 + phase * 1.7);
            vec3 orange = vec3(1.0, 0.24, 0.035) * fire * uDarkness;
            float glass = 0.0;
            for (int i = 0; i < 3; ++i) {
                vec4 pane = uSteamCabinWindows[i];
                vec2 edge = vec2(0.65 / 512.0, 0.65 / 256.0);
                vec2 inside = smoothstep(pane.xy, pane.xy + edge, fract(uv)) *
                              (1.0 - smoothstep(pane.zw - edge, pane.zw, fract(uv)));
                glass = max(glass, inside.x * inside.y);
            }
            glass *= step(0.0, vLocal.z) * step(1.3, vLocal.y) * (1.0 - step(2.6, vLocal.y));
            lit += orange * glass * (0.32 + dot(texel.rgb, vec3(0.08)));
            // The cab is open toward the tender. Illuminate its existing
            // backhead, floor and inner walls; do not fill the opening with
            // an emissive rectangle or light the outside of the boiler.
            vec3 delta = vec3(0.0, 1.55, 1.55) - vLocal;
            float distance2 = dot(delta, delta);
            float interior = step(1.10, vLocal.z) * (1.0 - step(2.66, vLocal.z)) *
                             step(1.27, vLocal.y) * (1.0 - step(2.9, vLocal.y));
            float facing = max(dot(localNormal, delta * inversesqrt(max(distance2, 0.01))), 0.0);
            lit += orange * (color.rgb * 0.75 + vec3(0.035)) * interior * facing * (1.4 / (1.0 + distance2 * 3.0));
        }
        if (uCabinFallback && mod(floor(vLights / 4.0), 2.0) > 0.5) {
            // The native specular maps distinguish window glass from the
            // painted sides on the public transport models, including DLCs.
            vec3 p = (vLocal - uVehicleMin) / max(uVehicleMax - uVehicleMin, vec3(0.01));
            vec3 spec = texture(uSpecular, uv).rgb;
            float sides = uCabinKind == 1 ? 1.0 : smoothstep(0.25, 0.65, uCabinKind == 2 ? max(abs(vLocalNormal.x), abs(vLocalNormal.z)) : abs(vLocalNormal.x));
            float passengerArea = uCabinKind == 2 ? 1.0 : smoothstep(0.08, 0.20, p.z) * (1.0 - smoothstep(0.88, 0.98, p.z));
            float specularGlass = smoothstep(uCabinKind == 1 ? 0.68 : 0.35, uCabinKind == 1 ? 0.88 : 0.55, min(spec.r, min(spec.g, spec.b)));
            // A ship's mast can be much taller than its cabin. Measure boat
            // windows above the waterline, independently of the mesh bounds.
            float cabinHeight = uCabinKind == 2 ? smoothstep(0.10, 0.60, vLocal.y) :
                                uCabinKind == 1 ? smoothstep(0.08, 0.20, p.y) : smoothstep(0.25, 0.40, p.y);
            float glass = specularGlass * cabinHeight * sides * passengerArea *
                          (uCabinKind == 1 ? 1.0 : (1.0 - smoothstep(0.25, 0.65, abs(vLocalNormal.y))));
            // Warm passenger compartments, with land-vehicle windscreens
            // excluded by the side and passenger-area masks above.
            lit += vec3(1.0, 0.83, 0.57) * glass * uDarkness * (0.65 + 0.65 * dot(texel.rgb, vec3(0.299, 0.587, 0.114)));
            if (uTransitVehicle) {
                // A driver's cab stays dimmer than the passenger compartment.
                // Its glazing and destination letters still need to be visible.
                float frontCab = (1.0 - smoothstep(0.06, 0.20, p.z)) * smoothstep(0.3, 0.7, -vLocalNormal.z);
                float frontOn = mod(vLights, 2.0);
                lit += vec3(1.0, 0.83, 0.57) * specularGlass * cabinHeight * frontCab * frontOn * uDarkness * 0.65;
                vec2 letterStep = 5.0 / vec2(textureSize(uDiffuse, 0));
                vec3 neighbours = (texture(uDiffuse, uv + vec2(letterStep.x, 0.0)).rgb +
                                   texture(uDiffuse, uv - vec2(letterStep.x, 0.0)).rgb +
                                   texture(uDiffuse, uv + vec2(0.0, letterStep.y)).rgb +
                                   texture(uDiffuse, uv - vec2(0.0, letterStep.y)).rgb) * 0.25;
                float lettering = smoothstep(0.025, 0.14, dot(texel.rgb - neighbours, vec3(0.299, 0.587, 0.114))) *
                                  (1.0 - smoothstep(0.10, 0.25, dot(neighbours, vec3(0.299, 0.587, 0.114))));
                float signHeight = smoothstep(0.48, 0.65, p.y);
                lit += texel.rgb * lettering * (1.0 - specularGlass) * signHeight * frontCab * frontOn * uDarkness * 3.0;
            }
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
            float platform = 1.0 - smoothstep(uStationLamp.y + 0.2, uStationLamp.y + 1.2, vLocal.y);
            float lighting = pool * belowLamp * platform * (0.25 + 1.25 * max(flatNormal.y, 0.0));
            lit += vec3(1.0, 0.88, 0.66) * material * lighting * uDarkness;
        }
        if (uBigBenClock && uDarkness > 0.0) {
            // The four faces share one authored dial in the diffuse atlas.
            // Light its pale glass, retaining the dark hands and numerals.
            vec2 dial = (fract(uv) - vec2(0.724, 0.090)) / vec2(0.160, 0.080);
            float face = 1.0 - smoothstep(0.94, 1.0, length(dial));
            vec3 dialLight = texel.rgb * vec3(1.22, 1.25, 1.15);
            lit = mix(lit, dialLight, face * uDarkness * 0.98);
        }
        if (uBigBenClock && uDarkness > 0.0) {
            // Green floodlights pick out the open belfry just above the dial.
            float gallery = smoothstep(68.0, 68.6, vLocal.y) * (1.0 - smoothstep(70.8, 71.3, vLocal.y));
            float vertical = 1.0 - smoothstep(0.12, 0.35, abs(localNormal.y));
            float stone = dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            lit += vec3(0.08, 0.95, 0.17) * stone * gallery * vertical * uDarkness * 0.9;
        }
        if (uLouvrePyramid && uDarkness > 0.0) {
            // The authored specular atlas separates glazing from the metal
            // lattice, paving and basin. Only glass above the plinth glows.
            vec3 glazing = texture(uSpecular, uv).rgb;
            float pane = smoothstep(0.35, 0.65, min(glazing.r, min(glazing.g, glazing.b)));
            float abovePlinth = smoothstep(0.25, 1.25, vLocal.y);
            float face = 1.0 - smoothstep(0.90, 0.98, abs(localNormal.y));
            float detail = 0.45 + 0.55 * dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            lit += vec3(1.0, 0.86, 0.64) * pane * abovePlinth * face * detail * uDarkness * 1.05;
        }
        if (uMonument && uDarkness > 0.0 && vLocal.y > 0.4) {
            float material = dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            float facade = 1.0 - 0.75 * abs(vLocalNormal.y);
            float uplight = 0.35 + 0.65 * exp(-max(vLocal.y, 0.0) * 0.045);
            lit += vec3(1.0, 0.82, 0.58) * material * facade * uplight * uDarkness * 1.25;
        }
        if (uEiffel && uDarkness > 0.0) {
            vec3 localNormal = normalize(gl_FrontFacing ? vLocalNormal : -vLocalNormal);
            float occlusion = texture(uOcclusion, uSwapUv ? vUv : vUv2).r;
            vec3 lux = eiffelFloodlights(vLocal, localNormal);
            float strength = uLandmarkLight == 2 ? 1.0 : 0.55;
            // Brown painted iron reflects the projectors' light. Dark beams
            // and shadowed recesses keep their original texture and depth.
            vec3 reflected = color.rgb * lux * (0.22 + 0.78 * occlusion) * strength;
            // Compress bright projector hotspots gently instead of clipping
            // the texture and lattice edges to flat yellow or magenta.
            lit += (reflected / (vec3(1.0) + reflected)) * uDarkness;
        }
        if (uProjectorCount > 0 && uDarkness > 0.0) {
            float occlusion = texture(uOcclusion, uSwapUv ? vUv : vUv2).r;
            vec3 lux = landmarkFloodlights(vLocal, localNormal);
            float strength = uArc ? 0.24 : (uLandmarkLight == 2 ? 1.0 : 0.55);
            vec3 reflected = color.rgb * lux * (0.18 + 0.82 * occlusion) * strength;
            // A shared exposure preserves hue and detail in white stone;
            // per-channel compression would bleach coloured light to white.
            float peak = max(reflected.r, max(reflected.g, reflected.b));
            lit += reflected / (1.0 + peak) * uDarkness;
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
            float bulbDistance = length(vLocal - uLampAnchor);
            if (uDoubleLamp) bulbDistance = min(bulbDistance, length(vLocal - uLampAnchorSecond));
            float nearBulb = 1.0 - smoothstep(0.22, 0.65, bulbDistance);
            vec3 lamp = uLampRadius > 0.0 ? vec3(1.0, 0.72, 0.40) : vec3(1.0, 0.91, 0.74);
            lit += lamp * nearBulb * uDarkness * (0.55 + 0.85 * max(texel.r, max(texel.g, texel.b)));
        }
    }
    if (marked) lit = mix(lit, vec3(1.0, 0.12, 0.05) * (0.35 + dot(lit, vec3(0.5))), 0.6);
    lit = mix(lit, vOverlay.rgb, vOverlay.a); // a data mode's colour (FUN_100ec350)
    oColor = vec4(uGlow ? lit : applyFog(lit, vPosition), color.a * uOpacity);
}
)";

constexpr const char* kProjectorVertex = R"(
layout(location = 0) in vec3 aPosition;
uniform mat4 uViewProjection;
void main() { gl_Position = uViewProjection * vec4(aPosition, 1.0); }
)";
constexpr const char* kProjectorFragment = R"(
void main() {}
)";

constexpr const char* kShadowFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
in vec2 vUv;
in vec2 vUv2;
in float vSignAnimation;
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

// The surface map: the class of each way's part, seen from above.
constexpr const char* kSurfaceFragment = R"(
in vec2 vUv;
in vec2 vUv2;
out vec4 oColor;
uniform sampler2D uDiffuse;
uniform bool uAlphaTest;
uniform bool uSwapUv;
uniform int uSurfaceClass;
void main() {
    if (uAlphaTest && texture(uDiffuse, uSwapUv ? vUv2 : vUv).a < 0.5) discard;
    oColor = vec4(float(uSurfaceClass) / 8.0, 0.0, 0.0, 1.0);
}
)";

// The distances baked from the surface map, as the weather mod's
// weather_edges: rays in 8 directions out to 2.2 m. Green: to another class;
// blue: to a roadway; alpha: to a way that is not a roadway. 2.5 m and more
// read as far.
constexpr const char* kSurfaceBakeFragment = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uClasses;
uniform float uUvPerMetre;
int classAt(vec2 uv) {
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return -1;
    return int(texture(uClasses, uv).r * 8.0 + 0.5);
}
void main() {
    int own = classAt(vUv);
    float dEdge = 2.5, dRoad = 2.5, dHigh = 2.5;
    float radii[5] = float[5](0.3, 0.6, 1.0, 1.5, 2.2);
    for (int r = 0; r < 5; ++r) {
        for (int k = 0; k < 8; ++k) {
            float a = float(k) * 0.7853982 + float(r) * 0.39;
            int c = classAt(vUv + radii[r] * uUvPerMetre * vec2(cos(a), sin(a)));
            if (c <= 0 || c == own) continue;
            dEdge = min(dEdge, radii[r]);
            if (c == 4) dRoad = min(dRoad, radii[r]);
            else dHigh = min(dHigh, radii[r]);
        }
    }
    oColor = vec4(float(own) / 8.0, dEdge / 2.5, dRoad / 2.5, dHigh / 2.5);
}
)";

// Short, low tyre spray: a thin fan of droplets and a little trailing haze.
// Stable per-vehicle seeds prevent the particles from reshuffling as a car moves.
constexpr int kSprayEmitters = 48;
constexpr int kSprayDrops = 96;
constexpr const char* kSprayVertex = R"(
uniform vec4 uEmitter[48]; // position, yaw
uniform vec4 uMotion[48];  // speed, rear axle, water strength, stable seed
uniform vec4 uWheel[48];   // half track, pitch
uniform float uTime, uPixelScale;
uniform vec3 uRight, uUp;
out vec2 vCorner;
out vec3 vPosition;
out float vAlpha;
flat out int vMist;
flat out float vSeed, vFloor;
float hash(float n) { return fract(sin(n) * 43758.5453); }
void hide() {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vAlpha = 0.0; vPosition = vec3(0.0); vCorner = vec2(0.0);
    vMist = 0; vSeed = 0.0; vFloor = 0.0;
}
void main() {
    int quad = gl_VertexID / 6, corner = gl_VertexID % 6;
    int e = quad / 96, j = quad % 96;
    vec4 em = uEmitter[e], mo = uMotion[e], wheelInfo = uWheel[e];
    vec2 c = vec2[6](vec2(-1,-1), vec2(1,-1), vec2(1,1), vec2(-1,-1), vec2(1,1), vec2(-1,1))[corner];
    bool mist = j < 32;
    float seed = float(j) * 7.13 + mo.w * 0.013;
    float sprayActive = smoothstep(hash(seed + 21.3) - 0.12, hash(seed + 21.3) + 0.12, mo.z);
    if (sprayActive <= 0.001) { hide(); return; }
    float life = mist ? 0.24 + 0.20 * hash(seed) : 0.12 + 0.16 * hash(seed);
    float age = fract(uTime / life + hash(seed + 1.7)) * life;
    float t = age / life;
    float cp = cos(wheelInfo.y), sp = sin(wheelInfo.y);
    vec3 back = vec3(sin(em.w) * cp, -sp, cos(em.w) * cp);
    vec3 side = vec3(cos(em.w), 0.0, -sin(em.w));
    float wheel = (j & 1) == 0 ? -1.0 : 1.0;
    vec3 start = em.xyz + back * (mo.y + mo.x * age) + side * wheel * wheelInfo.x;
    vFloor = start.y;
    start.y += 0.06;
    vec3 p;
    float distanceFade = 1.0 - smoothstep(65.0, 140.0, distance(start, uEye));
    if (mist) {
        float drag = (1.0 - exp(-4.0 * age)) / 4.0;
        vec3 velocity = -back * mo.x * 0.45 + side * wheel * (0.2 + 0.35 * hash(seed + 6.1));
        p = start + velocity * drag + vec3(0.0, age * 0.25, 0.0);
        vec3 view = normalize(uEye - p);
        vec3 along = back - view * dot(back, view);
        along = dot(along, along) > 0.001 ? normalize(along) : uUp;
        vec3 across = normalize(cross(view, along));
        float width = 0.025 + 0.10 * t;
        float halfLength = 0.06 + 0.28 * t;
        vPosition = p + across * c.x * width + along * c.y * halfLength;
        vAlpha = 0.10 * sprayActive * mo.z * smoothstep(0.0, 0.10, t) * (1.0-t) * (1.0-t) * distanceFade;
    } else {
        vec3 velocity = -back * (mo.x * 0.72 - 0.5) + side * wheel * (0.25 + 0.6 * hash(seed + 6.1));
        velocity.y += 0.45 + 0.85 * hash(seed + 7.3);
        float drag = (1.0 - exp(-3.0 * age)) / 3.0;
        p = start + velocity * drag - vec3(0.0, 4.9 * age * age, 0.0);
        vec3 vel = velocity * exp(-3.0 * age) - vec3(0.0, 9.8 * age, 0.0);
        vec3 along = normalize(vel);
        vec3 across = cross(along, p-uEye);
        across = dot(across, across) > 0.001 ? normalize(across) : uRight;
        float physicalWidth = 0.0015 + 0.0015 * hash(seed + 9.1);
        float width = max(physicalWidth, distance(p,uEye) * uPixelScale * 0.4);
        float halfLength = min(0.05, 0.012 + 0.003 * length(vel));
        vPosition = p + across * c.x * width + along * c.y * halfLength;
        // Subpixel drops lose coverage rather than becoming fat white beads.
        vAlpha = 0.18 * sprayActive * mo.z * (1.0-t) * distanceFade * physicalWidth / width;
    }
    vCorner = c; vMist = mist ? 1 : 0; vSeed = seed;
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";
constexpr const char* kSprayFragment = R"(
in vec2 vCorner;
in vec3 vPosition;
in float vAlpha;
flat in int vMist;
flat in float vSeed, vFloor;
out vec4 oColor;
void main() {
    float contact = smoothstep(0.0, 0.055, vPosition.y-vFloor);
    float edge = 1.0-smoothstep(0.65, 1.0, max(abs(vCorner.x),abs(vCorner.y)));
    float alpha;
    if (vMist == 1) {
        float grain = valueNoise(vCorner * 5.0 + vec2(vSeed, vSeed * 0.37));
        alpha = exp(-dot(vCorner,vCorner)*3.0) * mix(0.3,1.0,grain);
    } else alpha = exp(-vCorner.x*vCorner.x*5.0) * pow(max(0.0,1.0-abs(vCorner.y)),2.0);
    vec3 light = uAmbient * 0.75 + uSunColor * 0.20 + streetLighting(vPosition,vec3(0,1,0)) * 0.25;
    vec3 color = mix(vec3(0.70,0.73,0.75)*light, uFogColor, 0.45);
    float fog = fogFactor(vPosition);
    oColor = vec4(mix(color,uFogColor,fog), alpha * edge * contact * vAlpha * (1.0-fog));
}
)";

constexpr const char* kTerrainVertex = R"(
layout(location = 0) in vec2 aCell;
uniform isampler2D uHeight;
uniform vec2 uChunk;
uniform float uCellSize;
uniform bool uFillGaps;
out vec3 vPosition;
out vec3 vNormal;
float heightAt(ivec2 c) {
    return float(texelFetch(uHeight, clamp(c, ivec2(0), textureSize(uHeight, 0) - 1), 0).r) * (3.0 / 256.0);
}
void main() {
    ivec2 c = min(ivec2(uChunk + aCell), textureSize(uHeight, 0));
    vPosition = vec3(float(c.x) * uCellSize, heightAt(c), float(c.y) * uCellSize);
    vNormal = vec3(heightAt(c - ivec2(1, 0)) - heightAt(c + ivec2(1, 0)), 2.0 * uCellSize,
                   heightAt(c - ivec2(0, 1)) - heightAt(c + ivec2(0, 1)));
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
    if (uFillGaps && gl_Position.z <= gl_Position.w && gl_Position.z >= -gl_Position.w)
        gl_Position.z = gl_Position.w;
}
)";

constexpr const char* kTerrainFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
out vec4 oColor;
uniform usampler2D uAttributes; // r: cell attributes, g: paved triangles
uniform sampler2DArray uGround;
uniform sampler2D uFoundationTexture;
uniform float uCellSize;
uniform bool uUnderground;
uniform bool uFoundation;
uniform bool uFillGaps;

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
    case 0u: return texture(uGround, vec3(uv, 6.0)).rgb;
    case 1u: return texture(uGround, vec3(uv, 7.0)).rgb;
    case 2u: return texture(uGround, vec3(uv, 8.0)).rgb;
    case 3u: return texture(uGround, vec3(uv, 9.0)).rgb;
    case 4u: return texture(uGround, vec3(uv, 10.0)).rgb;
    case 5u: return texture(uGround, vec3(uv, 11.0)).rgb;
    case 6u: return texture(uGround, vec3(uv, 12.0)).rgb;
    }
    return texture(uGround, vec3(uv, 13.0)).rgb;
}
void main() {
    vec2 grid = vPosition.xz / uCellSize;
    ivec2 cell = min(ivec2(grid), textureSize(uAttributes, 0) - 1);
    uvec2 info = texelFetch(uAttributes, cell, 0).rg;
    uint attributes = info.r;
    vec3 faceNormal = normalize(cross(dFdx(vPosition), dFdy(vPosition)));

    // Which of the cell's four triangles is this? 0: -z, 1: +x, 2: +z, 3: -x.
    vec2 f = fract(grid) - 0.5;
    int quarter = abs(f.x) > abs(f.y) ? (f.x > 0.0 ? 1 : 3) : (f.y > 0.0 ? 2 : 0);
    bool covered = ((attributes >> (8 + quarter)) & 1u) != 0u;
    bool paved = ((info.g >> quarter) & 1u) != 0u;
    // Covered triangles are replaced by the object's mesh: lowering them
    // still seals tunnel portals and puts grass across retaining walls.
    // Paved buildings use the ground itself for their yard surface.
    // Match the road mesh's MSAA coverage. A pixel-centre discard removes
    // terrain from samples outside the road as well, exposing the clear sky
    // as dotted white seams. Compute only the cutout per sample; keep the
    // lighting and wet-ground shading once per pixel.
    int coverage = 0;
    int samples = max(gl_NumSamples, 1);
    for (int sampleIndex = 0; sampleIndex < samples; ++sampleIndex) {
        vec2 sampleGrid = interpolateAtSample(vPosition, sampleIndex).xz / uCellSize;
        ivec2 sampleCell = clamp(ivec2(sampleGrid), ivec2(0), textureSize(uAttributes, 0)-1);
        uvec2 sampleInfo = texelFetch(uAttributes, sampleCell, 0).rg;
        vec2 q = fract(sampleGrid)-0.5;
        int triangle = abs(q.x)>abs(q.y) ? (q.x>0.0 ? 1 : 3) : (q.y>0.0 ? 2 : 0);
        bool sampleCovered = ((sampleInfo.r >> (8+triangle)) & 1u) != 0u;
        bool samplePaved = ((sampleInfo.g >> triangle) & 1u) != 0u;
        bool hole = (sampleCovered && !samplePaved) || (uUnderground && (sampleInfo.g & 0x100u) != 0u);
        bool sampleFoundation = sampleCovered && samplePaved && abs(faceNormal.y)<0.75;
        // A later pass fills visible gaps under imperfect surface meshes,
        // but keeps intentional openings (the high nibble) unobstructed.
        bool gap = sampleCovered && !samplePaved && (sampleInfo.g & (16u << triangle)) == 0u;
        if (uFillGaps ? gap : (!hole && uFoundation == sampleFoundation)) coverage |= 1 << sampleIndex;
    }
    gl_SampleMask[0] = coverage;
    if (coverage == 0) discard;

    vec3 normal = normalize(vNormal);
    // Paved platforms on a bank retain the ground below them. Their steep
    // faces use the engine's base material, not the grass of the cell.
    bool foundation = uFoundation;
    vec2 uv = vPosition.xz / 24.0;
    vec3 color;
    if (foundation) {
        normal = dot(faceNormal, normal) < 0.0 ? -faceNormal : faceNormal;
        vec2 wallUv = vec2(abs(normal.x) > abs(normal.z) ? vPosition.z : vPosition.x, vPosition.y) / 6.0;
        color = texture(uFoundationTexture, wallUv).rgb;
    } else if ((attributes & 0x20u) != 0u) {
        uint kind = attributes & 3u;
        vec2 fieldUv = (kind & 1u) != 0u ? uv.yx : uv;
        color = kind < 2u ? texture(uGround, vec3(fieldUv, 4.0)).rgb : texture(uGround, vec3(fieldUv, 5.0)).rgb;
    } else if ((attributes & 0x08u) != 0u) {
        color = yard(attributes & 7u, vPosition.xz / 6.0);
    } else {
        vec2 p = grid - 0.5;
        ivec2 c = ivec2(floor(p));
        vec2 w = fract(p);
        float worn = mix(mix(wear(c), wear(c + ivec2(1, 0)), w.x), mix(wear(c + ivec2(0, 1)), wear(c + ivec2(1, 1)), w.x), w.y);
        color = mix(texture(uGround, vec3(uv, 0.0)).rgb, texture(uGround, vec3(uv, 1.0)).rgb, worn);
        color = mix(color, texture(uGround, vec3(uv, 2.0)).rgb, clamp(-vPosition.y - 3.0, 0.0, 1.0));
    }
    if ((attributes & 0x28u) == 0u && !covered) {
        // The grass through the year: fresh in spring, straw when dry or in winter.
        float grass = 1.0 - clamp(-vPosition.y - 3.0, 0.0, 1.0);
        vec3 straw = vec3(dot(color, vec3(0.45, 0.45, 0.1))) * vec3(1.25, 1.05, 0.62);
        color = mix(color, straw, grass * max(uSeason.w, uSeason.y * 0.35) * 0.75);
        color = mix(color, color * vec3(1.0, 1.12, 0.85), grass * uSeason.x * 0.5);
        color = mix(color, texture(uGround, vec3(uv, 3.0)).rgb, smoothstep(0.75, 0.55, normal.y));
    }
    // The map editor's brush under the pointer (attribute 0x4000).
    if ((attributes & 0x4000u) != 0u) color = mix(color, vec3(1.0, 1.0, 0.55), 0.35);
    float snow = 0.0;
    if (!uUnderground && uSnowCover > 0.0) {
        float retention = 1.15;
        if (covered && !paved) retention = 0.35;
        else if (paved || (attributes & 0x08u) != 0u)
            retention = 0.58 + 0.45 * snowBank(cell, fract(grid));
        snow = snowOn(vPosition, normal, uSnowCover * retention);
    }
    color = snow > 0.0 ? mix(color, snowMaterial(color, vPosition), snow) : color;
    vec3 surfaceNormal = snow > 0.0 ? normalize(mix(normal, snowNormal(normal, vPosition), snow)) : normal;
    vec3 lit = shade(color, surfaceNormal, 1.0, sunlight(vPosition, normal), streetLighting(vPosition, surfaceNormal));
    lit += (color * 0.8 + vec3(0.12)) * emergencyLighting(vPosition, normal);
    // Squares and paved ground as pavements, the rest as grass and earth.
    if (!uUnderground) lit = mix(lit, wetGround(lit, vPosition, normal, (paved || (attributes & 0x08u) != 0u) ? 3 : 1), 1.0 - snow);
    oColor = vec4(applyFog(lit, vPosition), 1.0);
}
)";

constexpr const char* kWaterVertex = R"(
uniform vec2 uWaterGrid;
out vec3 vPosition;
void main() {
    int tile = gl_VertexID / 6;
    int vertex = gl_VertexID % 6;
    const vec2 corners[6] = vec2[6](vec2(0,0), vec2(0,1), vec2(1,0), vec2(1,0), vec2(0,1), vec2(1,1));
    vec2 p = min((vec2(tile % int(uWaterGrid.x), tile / int(uWaterGrid.x)) + corners[vertex]) * (uWaterSpacing * 2.0), uSize);
    ivec2 cell = clamp(ivec2(p / uCellSize), ivec2(0), textureSize(uWaterKinds, 0) - 1);
    float displacement = waterState(p).r + swell(p, waterConditions(p).g, texelFetch(uWaterKinds, cell, 0).r).x;
    vPosition = vec3(p.x, uLevel + displacement, p.y);
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";

// Native normal textures, environment map and muted body palette. OpenCiM's
// material combines decoded normal slopes, filtered ripples, depth-dependent
// density and grazing reflections with the persistent simulated wave field.
// The depth scale still follows the native vertex alpha (255 steps of four
// terrain height units); optional planar reflections reuse the city render.
constexpr const char* kWaterFragment = R"(
in vec3 vPosition;
out vec4 oColor;
uniform sampler2D uWaves;   // water-n
uniform sampler2D uWaves2;  // signed spectral slopes
uniform samplerCube uSkyMap; // textures/envmap.dds
uniform sampler2D uReflection;
uniform mat4 uReflectionProjection;
uniform bool uHasReflection;
uniform bool uLiveSky;

uniform bool uUnderground;
float depthAt(ivec2 c) {
    int h = texelFetch(uHeight, clamp(c, ivec2(0), textureSize(uHeight, 0) - 1), 0).r;
    return float(clamp((uWaterUnits - h) >> 2, 0, 255)) / 255.0;
}
void main() {
    ivec2 cell = clamp(ivec2(vPosition.xz / uCellSize), ivec2(0), textureSize(uAttributes, 0) - 1);
    uvec2 info = texelFetch(uAttributes, cell, 0).rg;
    // Low terrain is not necessarily a river: dry depressions also occur
    // beneath placed buildings, parks and embankments. Respect the map's
    // explicit water mask before evaluating shoreline depth or reflections.
    if ((info.r & 0x2000u) == 0u) discard;
    if (uUnderground && (info.g & 0x100u) != 0u) discard;
    // The vertex colour's alpha, between the cell's corners.
    vec2 g = vPosition.xz / uCellSize;
    ivec2 c = ivec2(floor(g));
    vec2 f = g - vec2(c);
    float depth = mix(mix(depthAt(c), depthAt(c + ivec2(1, 0)), f.x), mix(depthAt(c + ivec2(0, 1)), depthAt(c + ivec2(1, 1)), f.x), f.y);
    if (depth <= 0.0) discard;
    float depthMetres = depth * (255.0 * 4.0 * 3.0 / 256.0);
    uint kind = texelFetch(uWaterKinds, cell, 0).r;
    float lake = kind == 1u ? 1.0 : 0.0;
    float sea = kind == 2u ? 1.0 : 0.0;
    vec2 p = vPosition.xz;
    float footprint = max(length(dFdx(p)), length(dFdy(p)));
    float fineFade = 1.0 - smoothstep(0.12, 0.85, footprint);
    vec2 conditions = waterConditions(p);
    float openness = conditions.g;
    float exposure = mix(conditions.r, 1.0, openness);
    vec3 longWave = swell(p, openness, kind);
    float wind = clamp(uWaterWind, 0.0, 3.5);
    float ripple = sqrt(wind * exposure) * smoothstep(0.0, 0.6, depthMetres);
    // Use the mip-filtered slopes directly. Independent scales and rotations
    // break up long specular bands without warping the sampling coordinates.
    mat2 turn = mat2(0.8, -0.6, 0.6, 0.8);
    mat2 crossWind = mat2(0.96, 0.28, -0.28, 0.96);
    vec2 a = texture(uWaves2, (turn * p - vec2(2.1, 0.0) * uTime) / 62.0).rg;
    vec2 b = texture(uWaves2, (crossWind * p - vec2(1.35, 0.0) * uTime) / 27.0).rg;
    vec2 fine = texture(uWaves, p / 12.0 - uTime * vec2(0.011, 0.006)).xy * 2.0 - 1.0;
    vec2 shortWaves = texture(uWaves2, (p - vec2(0.82, 0.24) * uTime) / 15.7).rg;
    vec2 detail = transpose(turn) * a + transpose(crossWind) * b * 0.85 + shortWaves * 0.55 + fine * fineFade;
    detail *= (0.036 + 0.016 * openness + sea * 0.012 - lake * 0.013) * ripple;

    vec4 state = waterState(p);
    vec2 slope = rainRipples(vPosition) * 1.4 - state.gb - longWave.yz;
    vec3 normal = normalize(vec3(detail.x + slope.x, 1.0, detail.y + slope.y));
    vec3 view = normalize(vPosition - uEye); // from the eye
    vec3 toSun = normalize(uToSun);
    float shadow = sunlight(vPosition + vec3(normal.x, 0.0, normal.z) * 2.5, vec3(0.0, 1.0, 0.0));
    float facing = clamp(dot(normal, -view), 0.0, 1.0);
    // Keep the native grey-green body colour. Depth changes its density;
    // the sky supplies the blue, rather than a saturated turquoise tint.
    vec3 material = mix(vec3(0.135, 0.205, 0.18), vec3(0.075, 0.126, 0.122),
                        1.0 - exp(-depthMetres * 0.45));
    material = mix(material, vec3(0.045, 0.155, 0.195), openness);
    vec3 diffuse = max(0.0, dot(normal, toSun)) * uSunColor * material * (0.2 + 0.8 * shadow);
    // Filter the sun glint and roll off highlights before bloom.
    float normalVariance = dot(dFdx(normal), dFdx(normal)) + dot(dFdy(normal), dFdy(normal));
    float rough = mix(0.085, 0.065, lake) + sea * 0.025;
    float a2 = rough * rough + min(normalVariance * 0.15, 0.006);
    vec3 halfVector = normalize(toSun - view);
    float nh = max(dot(normal, halfVector), 0.0);
    float nl = max(dot(normal, toSun), 0.0);
    float hv = max(dot(halfVector, -view), 0.0);
    float distributionDenom = 1.0 + nh * nh * (a2 - 1.0);
    float distribution = a2 / (3.141593 * distributionDenom * distributionDenom);
    float visibilityK = (rough + 1.0) * (rough + 1.0) * 0.125;
    float visibility = facing / max(facing * (1.0 - visibilityK) + visibilityK, 0.001) *
                       nl / max(nl * (1.0 - visibilityK) + visibilityK, 0.001);
    float sunFresnel = 0.02 + 0.98 * pow(1.0 - hv, 5.0);
    float glint = sunFresnel * distribution * visibility / max(4.0 * facing, 0.05);
    vec3 specular = uSunColor * (glint / (1.0 + 5.0 * glint)) * shadow;
    float fresnel = pow(1.0 - facing, 5.0);
    float r = 0.025 + 0.775 * fresnel + 0.10 * pow(1.0 - facing, 2.0);
    vec3 reflected = reflect(view, normal);
    float roughness = mix(3.8, 2.5, lake) + sea * 0.5 + (1.0 - fineFade) * 0.5;
    vec3 sky = textureLod(uSkyMap, reflected, roughness).rgb * (1.0 - 0.85 * uDarkness);
    // The sun already has a specular term. Limit a second highlight from the sky.
    if (uLiveSky) sky = min(atmosphericSky(reflected, false), vec3(1.0));
    if (uHasReflection) {
        vec4 projected = uReflectionProjection * vec4(vPosition, 1.0);
        vec2 reflectionUv = projected.xy / max(projected.w, 0.0001) * 0.5 + 0.5 + normal.xz * 0.055;
        vec2 blur = vec2(0.0007, 0.0004) * (1.0 - lake * 0.55);
        if (projected.w > 0.0 && all(greaterThan(reflectionUv, vec2(0.003))) && all(lessThan(reflectionUv, vec2(0.997)))) {
            vec3 scene = texture(uReflection, reflectionUv).rgb * 0.5 +
                         texture(uReflection, reflectionUv + blur).rgb * 0.25 +
                         texture(uReflection, reflectionUv - blur).rgb * 0.25;
            sky = mix(sky, scene, 0.8);
        }
    }
    vec3 body = uAmbient * material + diffuse;
    // The scene and reflected image use display colours. Blend their
    // approximate linear intensities so dark water still picks up the sky.
    vec3 color = sqrt(mix(body * body, sky * sky, r)) + specular;
    float alpha = clamp(1.0 - exp(-depthMetres * 0.62) + fresnel * 0.3, 0.0, 1.0);
    // Broken foam follows shallow wave crests, instead of a continuous grey
    // band at every quay. Hull foam keeps the simulation's persistent coverage.
    float grain = valueNoise(p * 1.3 - uTime * vec2(0.04, 0.025));
    float shallow = smoothstep(0.03, 0.22, depthMetres) * (1.0 - smoothstep(0.45, 1.4, depthMetres));
    float crest = smoothstep(0.025, 0.11, state.r + longWave.x);
    float shoreFoam = shallow * crest * smoothstep(0.38, 0.72, grain) * (0.035 + sea * 0.22);
    float foam = clamp(state.a * mix(0.15, 0.70, smoothstep(0.25, 0.8, grain)) + shoreFoam, 0.0, 0.65);
    vec3 foamLight = uAmbient * 0.65 + uSunColor * (0.25 + 0.20 * shadow);
    vec3 foamColor = vec3(0.62, 0.64, 0.63) * foamLight;
    color = mix(color, foamColor, foam);
    alpha = max(alpha, foam * 0.85);
    float fog = fogFactor(vPosition);
    oColor = vec4(mix(color, uFogColor, fog), clamp(alpha, 0.0, 1.0));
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
void main() {
    vec3 dir = normalize(uForward + uRight * vNdc.x * uTan.x + uUp * vNdc.y * uTan.y);
    oColor = vec4(atmosphericSky(dir, true), 1.0);
}
)";

// The way of a line (metro/shaders/path): path.dds moves along it one repeat
// a second, in the material's colour, flashing towards white when custom0.x
// is 1. Unlit, as the game's shader.
constexpr const char* kPathVertex = R"(
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUv;
uniform float uTimer;
out vec2 vUv;
void main() {
    vUv = vec2(aUv.x, aUv.y - uTimer);
    gl_Position = uViewProjection * vec4(aPosition, 1.0);
}
)";
constexpr const char* kPathFragment = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTexture;
uniform vec4 uColor;
uniform float uTimer, uPulse;
void main() {
    vec4 colour = mix(uColor, vec4(1.0), (0.5 + 0.5 * sin(uTimer * 6.0)) * uPulse);
    oColor = texture(uTexture, vUv) * colour;
}
)";

// Camera-facing glow around each bulb, depth-tested against the city.
// The centre stays at the real source; the soft halo has no polygon edge.
constexpr const char* kLampHaloVertex = R"(
layout(location = 4) in vec4 iPositionYaw;
layout(location = 5) in vec3 iScalePitch;
uniform vec3 uLampAnchor;
uniform vec3 uRight, uUp;
out vec2 vCorner;
out vec3 vPosition;
void main() {
    vec2 corners[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
    vCorner = corners[gl_VertexID];
    float c = cos(iPositionYaw.w), s = sin(iPositionYaw.w);
    vec3 local = uLampAnchor * vec3(iScalePitch.x, 1.0, iScalePitch.y);
    vPosition = iPositionYaw.xyz + vec3(c * local.x + s * local.z, local.y, -s * local.x + c * local.z);
    // Move only a few centimetres toward the eye to clear the bulb's housing.
    vec3 centre = vPosition + normalize(uEye - vPosition) * 0.18;
    float radius = 1.25;
    gl_Position = uViewProjection * vec4(centre + (uRight * vCorner.x + uUp * vCorner.y) * radius, 1.0);
}
)";
constexpr const char* kLampHaloFragment = R"(
in vec2 vCorner;
in vec3 vPosition;
out vec4 oColor;
uniform float uLampRadius;
void main() {
    float r2 = dot(vCorner, vCorner);
    float edge = 1.0 - smoothstep(0.35, 1.0, r2);
    float halo = exp(-r2 * 7.0) * 0.20 + exp(-r2 * 75.0) * 0.85;
    vec3 colour = uLampRadius > 0.0 ? vec3(1.0, 0.66, 0.32) : vec3(1.0, 0.88, 0.68);
    oColor = vec4(colour, halo * edge * uDarkness * (1.0 - fogFactor(vPosition)));
}
)";

// White xenon flashes fixed to the actual ironwork. A separate point pass
// keeps the flash core and its small optical halo visible at normal city zoom.
constexpr const char* kSparkleVertex = R"(
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 4) in vec4 iPositionYaw;
layout(location = 5) in vec3 iScalePitch;
uniform float uTime, uLandmarkTop, uPixelHeight;
out vec3 vPosition;
out vec2 vUv;
flat out float vFlash;
void main() {
    float c = cos(iPositionYaw.w), s = sin(iPositionYaw.w);
    mat3 turn = mat3(c, 0.0, -s, 0.0, 1.0, 0.0, s, 0.0, c);
    vec3 normal = turn * aNormal;
    vPosition = turn * (aPosition * vec3(iScalePitch.x, 1.0, iScalePitch.y)) + iPositionYaw.xyz;
    // A small offset prevents the points z-fighting with their own metal.
    vec3 towardsEye = normalize(uEye - vPosition);
    gl_Position = uViewProjection * vec4(vPosition + normal * 0.06 + towardsEye * 0.08, 1.0);
    gl_PointSize = clamp(uPixelHeight * 1.5 / max(gl_Position.w, 1.0), 2.5, 7.0);
    vUv = aUv;
    float seed = hash12(floor(aPosition.xz * 2.0) + vec2(floor(aPosition.y * 2.0) * 19.31));
    float cycle = uTime * (0.55 + seed * 0.7) + seed * 79.0;
    float event = hash12(vec2(seed * 317.0, floor(cycle)));
    float phase = fract(cycle);
    float pulse = smoothstep(0.0, 0.018, phase) * (1.0 - smoothstep(0.045, 0.13, phase));
    float facade = smoothstep(-0.05, 0.30, dot(normal, towardsEye));
    float onTower = step(4.5, aPosition.y) * (1.0 - smoothstep(0.92, 0.97, aPosition.y / uLandmarkTop));
    vFlash = pulse * step(0.40, event) * facade * onTower;
}
)";
constexpr const char* kSparkleFragment = R"(
in vec3 vPosition;
in vec2 vUv;
flat in float vFlash;
uniform sampler2D uDiffuse;
uniform bool uAlphaTest;
uniform float uSparkle;
out vec4 oColor;
void main() {
    if (vFlash < 0.001 || (uAlphaTest && texture(uDiffuse, vUv).a < 0.5)) discard;
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(p, p);
    float core = exp(-r2 * 24.0);
    float halo = exp(-r2 * 4.5) * 0.28;
    float star = (exp(-abs(p.x) * 32.0 - abs(p.y) * 5.0) + exp(-abs(p.y) * 32.0 - abs(p.x) * 5.0)) * 0.15;
    float edge = 1.0 - smoothstep(0.65, 1.0, r2);
    oColor = vec4(vec3(0.88, 0.94, 1.0), (core + halo + star) * 2.2 * edge * vFlash * uSparkle * uDarkness * (1.0 - fogFactor(vPosition)));
}
)";

// Four narrow, feathered shafts turn together around the summit. Their
// camera-facing cross section approximates light scattered in the night air;
// depth testing hides each shaft behind buildings and the tower itself.
constexpr const char* kBeaconVertex = R"(
layout(location = 4) in vec4 iPositionYaw;
layout(location = 5) in vec3 iScalePitch;
uniform vec3 uBeaconSource;
uniform float uTime, uBeamLength;
uniform int uBeamIndex;
out vec2 vBeam;
out vec3 vPosition;
flat out float vFacing;
void main() {
    vec2 corners[4] = vec2[4](vec2(0.0, -1.0), vec2(1.0, -1.0), vec2(0.0, 1.0), vec2(1.0, 1.0));
    vBeam = corners[gl_VertexID];
    float c = cos(iPositionYaw.w), s = sin(iPositionYaw.w);
    vec3 local = uBeaconSource * vec3(iScalePitch.x, 1.0, iScalePitch.y);
    vec3 origin = iPositionYaw.xyz + vec3(c * local.x + s * local.z, local.y, -s * local.x + c * local.z);
    float angle = uTime * 6.283185 / 60.0 + float(uBeamIndex) * 1.570796 + 0.35;
    vec3 direction = vec3(cos(angle), 0.008, sin(angle));
    vec3 toEye = normalize(uEye - origin);
    vec3 crossSection = normalize(cross(direction, toEye));
    float along = vBeam.x * uBeamLength;
    float width = 0.65 + along * 0.020;
    vPosition = origin + direction * along + crossSection * (vBeam.y * width);
    vFacing = pow(abs(dot(direction, toEye)), 8.0);
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";
constexpr const char* kBeaconFragment = R"(
in vec2 vBeam;
in vec3 vPosition;
flat in float vFacing;
uniform float uMist;
out vec4 oColor;
void main() {
    float edge = 1.0 - smoothstep(0.15, 1.0, abs(vBeam.y));
    float core = exp(-vBeam.y * vBeam.y * 22.0);
    float end = 1.0 - smoothstep(0.35, 1.0, vBeam.x);
    float range = exp(-vBeam.x * 3.0);
    float scatter = 0.24 + uMist * 0.20 + vFacing * 0.18;
    float alpha = (core * 0.55 + edge * 0.45) * end * range * scatter * uDarkness;
    oColor = vec4(vec3(0.78, 0.86, 1.0), alpha * (1.0 - fogFactor(vPosition) * 0.75));
}
)";

// Ballistic shells around the tower. Each spark has a few trailing samples;
// all positions are derived from time, so no particles or buffers accumulate.
constexpr const char* kFireworksVertex = R"(
layout(location = 4) in vec4 iPositionYaw;
uniform float uTime, uLandmarkTop, uPixelHeight;
uniform vec3 uFireworkOrigin;
uniform vec2 uLaunchRadius;
out vec3 vPosition;
flat out vec3 vColour;
flat out float vAlpha;
void main() {
    const int particles = 96, trails = 4;
    int trail = gl_VertexID % trails;
    int particle = (gl_VertexID / trails) % particles;
    int shell = gl_VertexID / (particles * trails);
    float seed = hash12(vec2(float(shell), 13.71) + iPositionYaw.xz * 0.013);
    float cycle = floor((uTime + seed * 7.0) / 7.0);
    float age = mod(uTime + seed * 7.0, 7.0) - float(trail) * 0.055;
    float random = hash12(vec2(float(shell), cycle + 17.0));
    float angle = seed * 6.283185 + cycle * 0.37;
    vec3 localLaunch = uFireworkOrigin + vec3(cos(angle) * uLaunchRadius.x, uLandmarkTop * 0.06, sin(angle) * uLaunchRadius.y) * (1.0 + random * 0.88);
    float c = cos(iPositionYaw.w), s = sin(iPositionYaw.w);
    vec3 launch = iPositionYaw.xyz + vec3(localLaunch.x * c + localLaunch.z * s, localLaunch.y, -localLaunch.x * s + localLaunch.z * c);
    float launchTime = 1.25;
    float upSpeed = uLandmarkTop * (0.64 + random * 0.28);
    vec3 burst = launch + vec3(0.0, upSpeed * launchTime - 10.0 * launchTime * launchTime, 0.0);
    float burstAge = age - launchTime;
    float life = 1.0 - smoothstep(2.0, 3.5, burstAge);
    float y = 1.0 - 2.0 * (float(particle) + 0.5) / float(particles);
    float phi = float(particle) * 2.399963 + seed * 6.283185;
    vec3 direction = vec3(cos(phi) * sqrt(1.0 - y * y), y, sin(phi) * sqrt(1.0 - y * y));
    float spread = uLandmarkTop * (0.10 + random * 0.065);
    float drag = (1.0 - exp(-max(burstAge, 0.0) * 0.65)) / 0.65;
    vPosition = burst + direction * spread * drag - vec3(0.0, 7.0 * burstAge * burstAge, 0.0);
    vAlpha = step(0.0, burstAge) * life * exp(-max(burstAge, 0.0) * 0.45) * pow(0.63, float(trail));
    float flicker = hash12(vec2(float(particle) + seed * 91.0, floor(uTime * 14.0)));
    vAlpha *= 0.65 + 0.35 * flicker;
    vColour = random < 0.38 ? vec3(1.0, 0.18, 0.49) : random < 0.78 ? vec3(0.64, 0.32, 1.0) : vec3(1.0, 0.82, 0.48);
    if (age >= 0.0 && age < launchTime && particle == 0) {
        vPosition = launch + vec3(0.0, upSpeed * age - 10.0 * age * age, 0.0);
        vColour = vec3(1.0, 0.76, 0.40);
        vAlpha = pow(0.65, float(trail));
    }
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
    gl_PointSize = clamp(uPixelHeight * 1.8 / max(gl_Position.w, 1.0), 2.0, 6.0);
}
)";
// shaders/particles: a picture facing the camera, coloured by the particle,
// lit by the ambient light (the vertex shader adds the omni lights, which the
// city has none of). With the enhanced night, added particles (flames) give
// their own light.
constexpr const char* kParticleVertex = R"(
layout(location = 0) in vec2 aCorner;
layout(location = 1) in vec4 iPositionSize;
layout(location = 2) in vec4 iColour;
layout(location = 3) in float iOrient;
uniform vec3 uRight, uUp;
out vec2 vUv;
out vec4 vColour;
out vec3 vPosition;
void main() {
    float c = cos(iOrient), s = sin(iOrient);
    vec2 turned = vec2(aCorner.x * c - aCorner.y * s, aCorner.x * s + aCorner.y * c);
    vPosition = iPositionSize.xyz + (uRight * turned.x + uUp * turned.y) * iPositionSize.w;
    vUv = aCorner * 0.5 + 0.5;
    vColour = iColour;
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";
constexpr const char* kParticleFragment = R"(
in vec2 vUv;
in vec4 vColour;
in vec3 vPosition;
out vec4 oColor;
uniform sampler2D uTexture;
uniform bool uAdditive, uGlow;
void main() {
    vec4 picture = texture(uTexture, vUv);
    float alpha = clamp(picture.a * vColour.a, 0.0, 1.0);
    if (alpha < 0.002) discard;
    vec3 light = uAdditive && uGlow ? vec3(1.0) : uAmbient;
    vec3 colour = light * vColour.rgb * picture.rgb;
    float fog = fogFactor(vPosition);
    if (uAdditive) oColor = vec4(colour * (1.0 - fog), alpha);
    else oColor = vec4(mix(surfaceExposure(colour), uFogColor, fog), alpha);
}
)";
constexpr const char* kFireworksFragment = R"(
in vec3 vPosition;
flat in vec3 vColour;
flat in float vAlpha;
out vec4 oColor;
void main() {
    if (vAlpha < 0.005) discard;
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(p, p);
    float glow = exp(-r2 * 18.0) + exp(-r2 * 3.5) * 0.22;
    float edge = 1.0 - smoothstep(0.7, 1.0, r2);
    oColor = vec4(mix(vColour, vec3(1.0), exp(-r2 * 25.0) * 0.55), glow * edge * vAlpha * 2.0 * (1.0 - fogFactor(vPosition)));
}
)";

// Optical bloom from the actual rendered highlights: it follows the lit
// lattice and white flash points, including their occlusion by buildings.
constexpr const char* kLandmarkGlowVertex = R"(
out vec2 vUv;
void main() {
    vUv = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(vUv * 2.0 - 1.0, 0.0, 1.0);
}
)";
constexpr const char* kLandmarkGlowFragment = R"(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uScene;
uniform float uStrength;
uniform vec2 uHighlightRange;
vec3 highlight(vec2 uv) {
    vec3 colour = texture(uScene, uv).rgb;
    float peak = max(colour.r, max(colour.g, colour.b));
    return colour * smoothstep(uHighlightRange.x, uHighlightRange.y, peak);
}
void main() {
    vec4 base = texture(uScene, vUv);
    vec2 pixel = 1.0 / vec2(textureSize(uScene, 0));
    vec3 glow = vec3(0.0);
    for (int ring = 0; ring < 3; ++ring) {
        float radius = ring == 0 ? 2.0 : ring == 1 ? 5.0 : 11.0;
        float weight = ring == 0 ? 0.50 : ring == 1 ? 0.33 : 0.17;
        for (int tap = 0; tap < 8; ++tap) {
            float angle = float(tap) * 0.785398 + float(ring) * 0.23;
            glow += highlight(vUv + vec2(cos(angle), sin(angle)) * pixel * radius) * (weight / 8.0);
        }
    }
    oColor = vec4(base.rgb + glow * uStrength, base.a);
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
uniform vec3 uGustOffset;
uniform float uPixelScale;
uniform float uTime;
uniform vec2 uSize; // length, width
uniform bool uSnow;
uniform vec3 uRight, uUp;
out vec2 vCorner;
out vec3 vPosition;
out float vFade;
out float vDropLight;
void main() {
    vDropLight = 0.65 + 0.7 * iSeed.w;
    vec3 p = iSeed.xyz * uBox + uVelocity * uTime * (0.85 + 0.3 * iSeed.w);
    if (uSnow) p += vec3(sin(uTime * 0.9 + iSeed.w * 40.0), 0.0, cos(uTime * 0.7 + iSeed.w * 31.0)) * 0.35;
    else p += uGustOffset;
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
        // Flakes of 2 to 6 pixels across, whatever the zoom, softer far away.
        float radius = uSize.y * (0.55 + 0.9 * iSeed.w);
        float apparent = clamp(radius, uPixelScale * depth * (1.0 + 0.8 * iSeed.w), uPixelScale * depth * (1.6 + 1.4 * iSeed.w));
        vFade *= smoothstep(2.0, 12.0, depth) * mix(1.0, 0.55, smoothstep(60.0, 500.0, depth));
        position = world + (uRight * aCorner.x + uUp * (aCorner.y * 2.0 - 1.0)) * apparent;
    } else {
        vec3 along = normalize(uVelocity);
        vec3 side = cross(along, world - uEye);
        side = length(side) > 0.001 ? normalize(side) : uRight;
        float depth = max(1.0, dot(world - uEye, cross(uUp, uRight)));
        float pixel = depth * uPixelScale;
        // About a pixel wide: thinner drops would vanish between the pixels.
        float width = clamp(uSize.y, pixel * 0.75, pixel * 1.1);
        // The streak a drop draws in a 1/30 s exposure, as the eye and a
        // camera see rain: long near, a few pixels far away.
        float dropLength = clamp(uSize.x * (0.65 + 0.7 * iSeed.w), pixel * 3.0, pixel * 30.0);
        // Far drops fainter, not gone: together they make the grey of a shower.
        vFade *= smoothstep(1.5, 6.0, depth) * mix(1.0, 0.45, smoothstep(40.0, 400.0, depth));
        position = world + side * aCorner.x * width + along * (aCorner.y - 0.5) * dropLength;
    }
    vPosition = position;
    gl_Position = uViewProjection * vec4(position, 1.0);
}
)";

constexpr const char* kFallFragment = R"(
in vec2 vCorner;
in vec3 vPosition;
in float vFade;
in float vDropLight;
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
        a = exp(-vCorner.x * vCorner.x * 2.5) * smoothstep(0.0, 0.18, vCorner.y) * (1.0 - smoothstep(0.35, 1.0, vCorner.y));
        color = (uAmbient * 0.85 + uSunColor * 0.18 + vec3(0.045, 0.055, 0.07)) * vDropLight;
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

// Periodic slope texture built once from a directional wave spectrum.
// Integer wave vectors give seamless edges. Random phases break up crests.
GLuint rippleTexture() {
    constexpr int size = 256;
    static const auto slopes = [] {
        std::vector<std::array<float, 2>> field(size * size);
        std::array<float, size> cosine{};
        for (int i = 0; i < size; ++i) cosine[i] = std::cos(6.2831853f * i / size);
        std::uint32_t seed = 719;
        const auto random = [&] {
            seed = 1664525u * seed + 1013904223u;
            return static_cast<float>(seed >> 8) / 16777216.0f;
        };
        for (int n = 0; n < 320; ++n) {
            const float angle = (random() + random() - 1) * 1.18f;
            const float frequency = 8 * std::pow(10.0f, random());
            const int kx = static_cast<int>(std::round(frequency * std::cos(angle)));
            const int kz = static_cast<int>(std::round(frequency * std::sin(angle)));
            const int phase = static_cast<int>(random() * size);
            for (int z = 0; z < size; ++z) for (int x = 0; x < size; ++x) {
                const float v = cosine[(x * kx + z * kz + phase) & (size - 1)] * (0.079f / frequency);
                auto& slope = field[z * size + x];
                slope[0] += kx * v;
                slope[1] += kz * v;
            }
        }
        return field;
    }();
    const GLuint texture = mapTexture(GL_RG16F, GL_RG, GL_FLOAT, size, size, slopes.data());
    gl::GenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    return texture;
}

void bindTexture(int unit, GLuint id) {
    gl::ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    glBindTexture(GL_TEXTURE_2D, id);
}

constexpr const char* kLightSuffix = "#light"; // of the lighter meshes in meshes_
constexpr int kProjectorUnit = 14;
constexpr int kShadowUnit = 15; // last one that every fragment shader may use
constexpr int kStreetLightUnit = 17; // shared by terrain and object fragments
constexpr int kSurfaceUnit = 18;    // the surface map of the wet ground
/// The level of the water in the terrain's height units: a corner below it is
/// under water (GSystem.dll, -0x140).
constexpr int kWaterUnits = -0x140;
/// Where the original engine goes over to its lighter meshes and stops drawing
/// GRID_ITEM_HIDE_LOD items (GSystem.dll, FUN_100d6ab0 and FUN_100eb5a0).
constexpr float kLightDistance = 300;
/// Extra width of the shadow map, so that it stays good while the camera
/// moves: $shadows.safeMargin in the game's engine.script.
constexpr float kShadowMargin = 1.4f;
/// Places of drops of rain or snowflakes, for the heaviest fall.
constexpr int kFallDrops = 24000;

const void* bufferOffset(std::size_t n) { return reinterpret_cast<const void*>(n); }

} // namespace

CityRenderer::CityRenderer(const Vfs& vfs, TextureCache& textures)
    : vfs_(vfs), textures_(textures), pathShader_(kCommon, kPathVertex, kPathFragment), surfaceShader_(kCommon, kObjectVertex, kSurfaceFragment), surfaceBakeShader_("", kLandmarkGlowVertex, kSurfaceBakeFragment), sprayShader_(kCommon, kSprayVertex, kSprayFragment), objectShader_(kCommon, kObjectVertex, kObjectFragment),
      terrainShader_(kCommon, kTerrainVertex, kTerrainFragment), waterShader_((std::string(kCommon) + kAtmosphericSky + kWaterSurface).c_str(), kWaterVertex, kWaterFragment), shadowShader_(kCommon, kObjectVertex, kShadowFragment),
      earthShader_(kCommon, kEarthVertex, kEarthFragment), skyShader_((std::string(kCommon) + kAtmosphericSky).c_str(), kSkyVertex, kSkyFragment), fallShader_(kCommon, kFallVertex, kFallFragment),
      lampHaloShader_(kCommon, kLampHaloVertex, kLampHaloFragment),
      sparkleShader_(kCommon, kSparkleVertex, kSparkleFragment), beaconShader_(kCommon, kBeaconVertex, kBeaconFragment), fireworksShader_(kCommon, kFireworksVertex, kFireworksFragment), particleShader_(kCommon, kParticleVertex, kParticleFragment),
      landmarkGlowShader_("", kLandmarkGlowVertex, kLandmarkGlowFragment), projectorShadowShader_("", kProjectorVertex, kProjectorFragment) {
    gl::GenBuffers(1, &instanceBuffer_);
    gl::GenVertexArrays(1, &emptyVao_);

    // A shadow map of one far texel: nothing is in the shade.
    const float farDepth = 1.0f;
    noShadows_ = mapTexture(GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_FLOAT, 1, 1, &farDepth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);

    // The lines' ways: position and texture coordinates, filled each frame.
    gl::GenVertexArrays(1, &pathVao_);
    gl::BindVertexArray(pathVao_);
    gl::GenBuffers(1, &pathBuffer_);
    gl::BindBuffer(GL_ARRAY_BUFFER, pathBuffer_);
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), bufferOffset(3 * sizeof(float)));
    gl::BindVertexArray(0);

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
    glDeleteTextures(1, &noShadows_);
    gl::DeleteBuffers(1, &instanceBuffer_);
    gl::DeleteBuffers(1, &fallBuffer_);
    if (particleBuffer_) gl::DeleteBuffers(1, &particleBuffer_);
    if (particleVao_) gl::DeleteVertexArrays(1, &particleVao_);
    gl::DeleteBuffers(1, &pathBuffer_);
    gl::DeleteVertexArrays(1, &pathVao_);
    gl::DeleteVertexArrays(1, &fallVao_);
    gl::DeleteVertexArrays(1, &emptyVao_);
    if (surfaceTarget_) gl::DeleteFramebuffers(1, &surfaceTarget_);
    if (surfaceInfoTarget_) gl::DeleteFramebuffers(1, &surfaceInfoTarget_);
    if (surfaceDepth_) gl::DeleteRenderbuffers(1, &surfaceDepth_);
    if (surfaceTexture_) glDeleteTextures(1, &surfaceTexture_);
    if (surfaceInfo_) glDeleteTextures(1, &surfaceInfo_);
    if (glowTarget_) gl::DeleteFramebuffers(1, &glowTarget_);
    if (glowTexture_) glDeleteTextures(1, &glowTexture_);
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
    if (reflectionTarget_) gl::DeleteFramebuffers(1, &reflectionTarget_);
    if (reflectionTexture_) glDeleteTextures(1, &reflectionTexture_);
    if (reflectionDepth_) gl::DeleteRenderbuffers(1, &reflectionDepth_);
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
    if (sceneTexture_) glDeleteTextures(1, &sceneTexture_);
    target_ = resolved_ = sceneTexture_ = 0;
    targetBuffers_ = {};
}

void CityRenderer::resizeTarget(int width, int height, int samples, bool hdr) {
    GLint most = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &most);
    samples = samples > 1 ? std::min(samples, most) : 0;
    if (width == targetWidth_ && height == targetHeight_ && samples == targetSamples_ && hdr == targetHdr_) return;
    targetWidth_ = width;
    targetHeight_ = height;
    targetSamples_ = samples;
    targetHdr_ = hdr;
    deleteTarget();
    gl::GenRenderbuffers(static_cast<GLsizei>(targetBuffers_.size()), targetBuffers_.data());
    const auto attach = [&](GLuint buffer, GLenum point, GLenum format, int count) {
        gl::BindRenderbuffer(GL_RENDERBUFFER, buffer);
        gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, count, format, width, height);
        gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, point, GL_RENDERBUFFER, buffer);
    };
    gl::GenFramebuffers(1, &target_);
    gl::BindFramebuffer(GL_FRAMEBUFFER, target_);
    attach(targetBuffers_[0], GL_COLOR_ATTACHMENT0, hdr ? GL_RGBA16F : GL_RGBA8, samples);
    attach(targetBuffers_[1], GL_DEPTH_ATTACHMENT, GL_DEPTH_COMPONENT24, samples);
    bool complete = gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (hdr) {
        // The picture the bloom pass reads (the engine's resolved RGBA16F texture).
        glGenTextures(1, &sceneTexture_);
        glBindTexture(GL_TEXTURE_2D, sceneTexture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        gl::GenFramebuffers(1, &resolved_);
        gl::BindFramebuffer(GL_FRAMEBUFFER, resolved_);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneTexture_, 0);
        complete = complete && gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    } else if (samples) {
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
    waterSurface_ = WaterSurface{};
    waterKinds_.clear();
    boatWakes_.clear();
    hasWater_ = false;
    for (GLuint* t : {&waterStateTexture_, &waterKindTexture_, &waterExposureTexture_, &waterTexture2_}) {
        if (*t) glDeleteTextures(1, t);
        *t = 0;
    }
    surfaceValid_ = false;
    for (auto& rig : projectorRigs_) if (rig.shadows) glDeleteTextures(1, &rig.shadows);
    projectorRigs_.clear();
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
    gl::EnableVertexAttribArray(9);
    gl::VertexAttribPointer(9, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), bufferOffset(offsetof(Vertex, color)));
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
    batch.vintageFireEngine = meshPath.find("metro/objects/vehicles/era1/fire-engine/") != std::string::npos;
    if (batch.vintageFireEngine) {
        batch.beacons[0] = {{-0.68783f, 2.34647f, -2.05f}, {1.0f, 0.025f, 0.008f}, true};
        batch.beacons[1] = {{ 0.68783f, 2.34647f, -2.05f}, {1.0f, 0.025f, 0.008f}, true};
        return;
    }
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

    std::shared_ptr<const RotorRig> rotors;
    if (def && (def->transport == 4 || def->name == meshPath)) {
        const auto script = stripExtension(meshPath) + ".script";
        if (vfs_.exists(script))
            if (auto rig = RotorRig::parse(vfs_.readText(script))) rotors = std::make_shared<RotorRig>(std::move(*rig));
    }
    std::vector<Part> parts;
    for (const SubMesh& s : mesh.subMeshes) {
        if (!s.indexCount) continue;
        Part part;
        if (rotors && s.material == rotors->material) part.rotors = rotors;
        part.first = s.firstIndex;
        part.count = static_cast<GLsizei>(s.indexCount);
        part.diffuse = part.occlusion = textures_.white().id;
        if (s.material == "#foundation") {
            part.diffuse = baseTexture_;
            part.snowRetention = 0;
            parts.push_back(part);
            continue;
        }

        // A name starting with '/' is a path in the game files (OpenCiM's
        // own models using a material of the game's), else a file beside the model.
        const bool absolute = !s.material.empty() && s.material.front() == '/';
        std::string folder = absolute ? parentPath(s.material.substr(1)) : parentPath(meshPath);
        const std::string path = absolute ? s.material.substr(1) + ".material" : folder + "/" + s.material + ".material";
        Material m;
        if (!replacement.name.empty() && replacement.name == s.material) {
            m = replacement;
            folder = parentPath(variation);
        } else if (vfs_.exists(path)) {
            m = Material::parse(vfs_.read(path));
        } else {
            log::debug("no material " + path);
        }
        bool binaryAlpha = false;
        if (!m.diffuse.empty()) {
            const auto& diffuse = textures_.get(folder + "/" + m.diffuse);
            part.diffuse = diffuse.id;
            if (toLower(m.diffuse) == "tram11.dds")
                part.headlampUv = {287.5f / 512.0f, 244.0f / 256.0f, 7.0f / 512.0f, 7.0f / 256.0f};
            if (toLower(m.diffuse) == "tram12.dds") {
                part.headlampUv = {406.5f / 512.0f, 214.0f / 256.0f, 4.5f / 512.0f, 3.0f / 256.0f};
                part.headlampUv2 = {501.0f / 512.0f, 214.0f / 256.0f, 4.5f / 512.0f, 3.0f / 256.0f};
            }
            if (toLower(m.diffuse) == "tram13.dds") {
                part.headlampUv = {429.0f / 512.0f, 225.0f / 256.0f, 4.0f / 512.0f, 2.5f / 256.0f};
                part.headlampUv2 = {484.0f / 512.0f, 225.0f / 256.0f, 4.0f / 512.0f, 2.5f / 256.0f};
            }
            binaryAlpha = diffuse.binaryAlpha;
        }
        if (!m.occlusion.empty()) part.occlusion = textures_.get(folder + "/" + m.occlusion).id;
        bool normalAlpha = false;
        if (!m.normal.empty()) {
            const auto& normal = textures_.get(folder + "/" + m.normal);
            part.normal = normal.id;
            normalAlpha = normal.id != textures_.white().id && !normal.binaryAlpha;
        }
        if (!m.specular.empty()) part.specular = textures_.get(folder + "/" + m.specular).id;
        if (!m.illumination.empty()) part.illumination = textures_.get(folder + "/" + m.illumination).id;
        // A missing file gives white, which means nothing in these maps.
        for (GLuint* map : {&part.normal, &part.specular, &part.illumination})
            if (*map == textures_.white().id) *map = 0;
        if (def && (kindOf(def) == Batch::Kind::Building || def->stop || stationModel(*def)) && part.specular) {
            // The specular maps of monuments, machinery and outdoor leisure
            // objects also contain bright metal. Infer windows only on indoor
            // building categories, or where a native light map confirms them.
            const std::string& category = def->category;
            if (part.illumination || def->stop || stationModel(*def) || cathedralModel(toLower(meshPath)) || category == "residential" || category == "blockhouses" ||
                category == "commercial" || category == "workplace" || category == "government" || landmarkModel(*def) == LandmarkModel::Buckingham || louvreModel(*def) == LouvreModel::Palace)
                part.windowSpecular = folder + "/" + m.specular;
            // Buckingham glazing includes grey panes, not only white highlights.
            if (landmarkModel(*def) == LandmarkModel::Buckingham) part.windowThreshold = 155;
            if (stationModel(*def) || cathedralModel(toLower(meshPath))) part.windowThreshold = 120;
        }
        if (!m.diffuse.empty()) {
            const SignProfile profile = signProfile(meshPath, part.illumination != 0);
            if (profile != SignProfile::None) {
                part.signMask = textures_.signMask(folder + "/" + m.diffuse,
                    part.illumination ? folder + "/" + m.illumination : "", profile);
                if (part.signMask) part.signStyle = profile == SignProfile::Theatre ? 2 :
                    profile == SignProfile::Restaurant || profile == SignProfile::ParisRestaurant ? 3 : 1;
                if (m.diffuse == "anim-ads01.dds") part.signFrameRate = 2.8f;
                else if (m.diffuse == "anim-ads02.dds") part.signFrameRate = 3.0f;
            }
        }
        part.tinted = (tint || (def && !def->colorMap.empty())) && m.alpha != Material::Alpha::None;
        // The spruce models retain their needles; other trees may also use the
        // atlas's upper-left sprites for branches covered in deciduous leaves.
        part.seasonalLeaves = kindOf(def) == Batch::Kind::Tree && part.tinted &&
            !meshPath.ends_with("/tree04.object") && !meshPath.ends_with("/tree05.object");
        // The birch's branches are baked into its foliage cards; removing the
        // cards leaves truncated trunks. Keep its crown until a bare mesh exists.
        part.winterCanopy = part.seasonalLeaves && meshPath.ends_with("/tree03.object");
        part.beaconLenses = beaconAtlas(meshPath, m.diffuse);
        switch (kindOf(def)) {
        case Batch::Kind::Way:
            if (def && def->type == "GRID_ITEM_ALLEY") {
                // Park paths are porous; avoid the glossy object fallback.
                part.snowRetention = 0.80f;
                part.surface = 2;
                break;
            }
            // The game supplies separate sidewalk and roadway materials.
            part.snowRetention = m.diffuse.starts_with("sidewalks") || m.name == "walkways"
                ? (m.diffuse.find("grass") != std::string::npos ? 1.15f : 0.80f)
                : 0.24f;
            part.surface = m.diffuse.starts_with("sidewalks") || m.name == "walkways"
                ? (m.diffuse.find("grass") != std::string::npos ? 1 : 3)
                : 4;
            break;
        case Batch::Kind::Tree:
            part.snowRetention = 0.43f;
            break;
        default:
            break;
        }
        // Private cars use the original era palettes, including when their
        // material is opaque. Some older diffuse maps have no paint alpha.
        const bool companyVehicle = def && !def->name.starts_with("era") &&
            ((def->transport >= 0 && def->transport <= 4) || def->transport == 7 ||
             (def->trailerTransport >= 0 && def->trailerTransport <= 4) || def->trailerTransport == 7 ||
             meshPath.find("/bus") != std::string::npos || meshPath.find("/tram") != std::string::npos ||
             meshPath.find("/metro/") != std::string::npos || meshPath.find("/waterbus") != std::string::npos);
        // The line's colour, the company's (linepanel.script), as the game's
        // shaders/default/colorize.fragment lays it: diffuse *= mix(1, colour,
        // mask), the mask being the normal map's alpha when the material has
        // one, else the diffuse map's alpha. No guessing.
        if (companyVehicle) {
            part.tinted = true;
            if (part.normal) part.paintMask = part.normal;
        }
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
        if (!companyVehicle && part.tinted && binaryAlpha && normalAlpha && part.diffuse == textures_.get(folder + "/" + m.diffuse).id) part.paintMask = part.normal;
        const bool tintMask = part.tinted && !tint && !(def && def->type == "GRID_ITEM_TREE");
        part.alphaTest = m.cutsOut(tintMask, binaryAlpha);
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

void CityRenderer::configureLandmarkProjectors(Batch& b) {
    for (std::size_t i = 0; i < projectorRigs_.size(); ++i) {
        if (projectorRigs_[i].mesh == b.mesh) { b.projectorRig = i + 1; return; }
    }
    ProjectorRig rig;
    rig.mesh = b.mesh;
    // Amber on Westminster's stone; keep Tower Bridge's distinct white/blue scheme.
    const Vec3 warm = b.landmark == LandmarkModel::Westminster ? Vec3{4.3f, 2.55f, 1.05f} : Vec3{4.0f, 3.36f, 2.52f};
    const Vec3 white{3.5f, 3.40f, 3.12f}, blue{0.55f, 1.55f, 3.2f};
    const Vec3 pink{4.1f, 0.24f, 1.24f}, violet{1.65f, 0.34f, 4.1f};
    const auto spot = [&](Vec3 from, Vec3 at, float fov, float aspect, float range, Vec3 colour, Vec3 festive) {
        Projector p;
        p.position = from;
        p.colour = colour;
        p.festive = festive;
        p.range = range;
        p.matrix = Mat4::perspective(fov * kPi / 180, aspect, 0.5f, range) * Mat4::lookAt(from, at, {0, 1, 0});
        rig.lamps.push_back(p);
    };
    if (b.arc) {
        // Eight ground pits around the Arc, each with a broad facade beam
        // and a narrower upper beam. Inspired by the photographed recessed
        // fixtures, not by an emissive wash on the monument's stone.
        const Vec3 stoneWhite{2.5f, 2.32f, 2.05f};
        const Vec3 stoneWarm{2.5f, 2.15f, 1.72f};
        for (float side : {-1.0f, 1.0f}) {
            const Vec3 colour = side > 0 ? stoneWhite : stoneWarm;
            for (float x : {-17.0f, 17.0f}) {
                const Vec3 pit{x, 0.3f, side * 25.0f};
                spot(pit, {x, 5, side * 11.5f}, 80, 0.85f, 65, colour * 0.5f, colour * 0.5f);
                spot(pit, {x, 23, side * 11.5f}, 68, 0.85f, 100, colour, colour);
                // The setback attic needs a shallower ray from the outer
                // parvis to clear the projecting cornice below it.
                spot({x, 0.3f, side * 43}, {x * 0.8f, 48, side * 10}, 46, 1.25f, 130, colour * 0.85f, colour * 0.85f);
            }
            for (float z : {-7.0f, 7.0f}) {
                const Vec3 pit{side * 36, 0.3f, z};
                spot(pit, {side * 23, 5, z * 0.7f}, 80, 0.85f, 65, stoneWhite * 0.5f, stoneWhite * 0.5f);
                spot(pit, {side * 23, 23, z * 0.7f}, 64, 0.85f, 100, stoneWhite, stoneWhite);
                spot({side * 51, 0.3f, z}, {side * 21, 48, z * 0.7f}, 46, 1.1f, 130, stoneWhite * 0.85f, stoneWhite * 0.85f);
            }
        }
        // Interior fixtures reveal the vault and inner piers. The mesh's
        // own depth atlas keeps opposite pillars and cornices in shadow.
        for (float x : {-11.5f, 11.5f}) for (float z : {-6.0f, 6.0f})
            spot({x, 0.5f, z}, {x * 0.35f, 26, z * 0.3f}, 64, 0.85f, 65, stoneWarm * 0.7f, stoneWarm * 0.7f);
    } else if (b.landmark == LandmarkModel::TowerBridge) {
        // The model is one tower, its approach arch and half of the suspended
        // span. Its bounds include the long span: they are not facade bounds.
        for (float x : {-1.0f, 1.0f}) for (float z : {-1.0f, 1.0f}) {
            spot({x * 11, 2, z * 9}, {x * 5, 23, z * 4}, 58, 0.70f, 55, white, white);
            // Smaller fixtures on the cornice pick out the upper turrets.
            spot({x * 8, 27, z * 6.5f}, {x * 5, 38, z * 3.5f}, 48, 0.75f, 24, warm * 0.8f, warm);
        }
        for (const Vec3& side : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1}})
            spot(side * 13 + Vec3{0, 2, 0}, side * 5 + Vec3{0, 20, 0}, 60, 0.9f, 48, white * 0.65f, white);
        for (float x : {-1.0f, 1.0f}) {
            spot({x * 9, 26, 10}, {x * 6, 29, 22}, 42, 0.65f, 24, blue, blue);
            spot({x * 12, 0.8f, -52}, {x * 5, 8, -51}, 62, 0.9f, 24, warm, warm);
            spot({x * 10, 1, -30}, {x * 6, 9, -16}, 44, 0.5f, 36, blue, blue);
        }
    } else if (b.mesh->boundsMax.x - b.mesh->boundsMin.x < 30) {
        // Big Ben is a separate narrow tower, not the palace's 120 m facade.
        for (float x : {-1.0f, 1.0f}) for (float z : {-1.0f, 1.0f}) {
            spot({x * 13, 1, z * 13}, {x * 5, 43, z * 5}, 42, 0.7f, 112, warm, x == z ? pink : violet);
            spot({x * 10, 60, z * 10}, {x * 5, 83, z * 5}, 48, 0.85f, 43, warm * 0.65f, violet);
        }
    } else {
        // Palace wall projectors stop at the roofline. The tall Victoria Tower
        // and central spire have their own fixtures above the adjoining roofs.
        for (int side = 0; side < 4; ++side) {
            const Vec3 out = side == 0 ? Vec3{1, 0, 0} : side == 1 ? Vec3{-1, 0, 0} : side == 2 ? Vec3{0, 0, 1} : Vec3{0, 0, -1};
            const Vec3 along{-out.z, 0, out.x};
            for (int lamp = 0; lamp < 4; ++lamp) {
                const Vec3 wall = out * 59 + along * (-45.0f + lamp * 30.0f);
                spot(wall + out * 9 + Vec3{0, 1, 0}, wall + Vec3{0, 21, 0}, 66, 0.85f, 48, warm * 0.9f, lamp % 2 ? violet : pink);
            }
        }
        for (float x : {-1.0f, 1.0f}) for (float z : {-1.0f, 1.0f}) {
            const Vec3 tower{47.3f, 0, 24.5f};
            spot(tower + Vec3{x * 20, 29, z * 20}, tower + Vec3{x * 10, 73, z * 10}, 43, 0.75f, 90, warm, x == z ? pink : violet);
            spot(tower + Vec3{x * 17, 71, z * 17}, tower + Vec3{x * 10, 93, z * 10}, 54, 0.8f, 43, warm * 0.65f, violet);
        }
        for (float x : {-1.0f, 1.0f})
            spot({x * 12, 27, 4.5f}, {x * 2, 53, 4.5f}, 48, 0.7f, 48, warm * 0.6f, violet);
    }
    // One atlas per mesh, reused by every placement and by its distant model.
    // The static geometry is rendered only here, never once per game frame.
    constexpr int tile = 256, width = tile * 8, height = tile * 4;
    GLint drawTarget, readTarget, viewport[4], program, vao, active, texture, arrayBuffer, polygonMode[2];
    GLboolean depthMask;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawTarget);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readTarget);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
    glGetIntegerv(GL_POLYGON_MODE, polygonMode);
    gl::ActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    const bool depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE), scissor = glIsEnabled(GL_SCISSOR_TEST);
    glGenTextures(1, &rig.shadows);
    glBindTexture(GL_TEXTURE_2D, rig.shadows);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    GLuint target, shadowVao;
    // The main VAO's instance attributes have no buffer until the first
    // culling pass. A position-only VAO also works during initial map loading.
    gl::GenVertexArrays(1, &shadowVao);
    gl::BindVertexArray(shadowVao);
    gl::BindBuffer(GL_ARRAY_BUFFER, b.mesh->vertices);
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), bufferOffset(offsetof(Vertex, position)));
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, b.mesh->indices);
    gl::GenFramebuffers(1, &target);
    gl::BindFramebuffer(GL_FRAMEBUFFER, target);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, rig.shadows, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
        projectorShadowShader_.use();
        for (std::size_t i = 0; i < rig.lamps.size(); ++i) {
            glViewport(static_cast<GLint>(i % 8) * tile, static_cast<GLint>(i / 8) * tile, tile, tile);
            projectorShadowShader_.set("uViewProjection", rig.lamps[i].matrix);
            for (const Part& part : b.parts) {
                if (part.pass != Part::Pass::Opaque) continue;
                glDrawElements(GL_TRIANGLES, part.count, GL_UNSIGNED_INT, bufferOffset(std::size_t(part.first) * 4));
            }
        }
    } else {
        log::warning("landmark projector shadows unavailable on this graphics driver");
        glDeleteTextures(1, &rig.shadows);
        rig.shadows = 0;
    }
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(drawTarget));
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(readTarget));
    gl::DeleteFramebuffers(1, &target);
    gl::DeleteVertexArrays(1, &shadowVao);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glDepthMask(depthMask);
    if (!depth) glDisable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    glPolygonMode(GL_FRONT_AND_BACK, static_cast<GLenum>(polygonMode[0]));
    gl::UseProgram(static_cast<GLuint>(program));
    gl::BindVertexArray(static_cast<GLuint>(vao));
    gl::BindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(arrayBuffer));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
    gl::ActiveTexture(static_cast<GLenum>(active));
    projectorRigs_.push_back(std::move(rig));
    b.projectorRig = projectorRigs_.size();
}

void CityRenderer::setLandmarkProjectors(const Batch& b, bool enabled) {
    const ProjectorRig* rig = enabled && b.projectorRig ? &projectorRigs_[b.projectorRig - 1] : nullptr;
    const int count = rig && rig->shadows ? static_cast<int>(rig->lamps.size()) : 0;
    objectShader_.set("uProjectorCount", count);
    objectShader_.set("uProjectorShadows", kProjectorUnit);
    if (!count) {
        // Keep the shadow sampler complete even on buildings without a rig.
        bindTexture(kProjectorUnit, noShadows_);
        return;
    }
    bindTexture(kProjectorUnit, rig->shadows);
    for (int i = 0; i < count; ++i) {
        const Projector& lamp = rig->lamps[static_cast<std::size_t>(i)];
        const std::string index = "[" + std::to_string(i) + "]";
        objectShader_.set(("uProjectorPosition" + index).c_str(), lamp.position.x, lamp.position.y, lamp.position.z, lamp.range);
        objectShader_.set(("uProjectorColour" + index).c_str(), lamp.colour);
        objectShader_.set(("uProjectorFestive" + index).c_str(), lamp.festive);
        objectShader_.set(("uProjectorMatrix" + index).c_str(), lamp.matrix);
    }
}

void CityRenderer::configureStreetLamp(Batch& b, const ObjectDef* def) {
    if (!def || !b.mesh) return;
    const std::string& path = def->meshPath;
    const std::string identity = toLower(def->name + " " + path);
    b.landmark = landmarkModel(*def);
    b.louvre = louvreModel(*def);
    b.arc = identity.find("arc_of_triumph") != std::string::npos || identity.find("arc_de_triomphe") != std::string::npos;
    if (b.arc || b.landmark == LandmarkModel::Westminster || b.landmark == LandmarkModel::TowerBridge)
        configureLandmarkProjectors(b);
    b.amusement = identity.find("amusement-park") != std::string::npos || identity.find("merry-go-round") != std::string::npos || identity.find("ferris-wheel") != std::string::npos;
    b.station = stationModel(*def);
    b.residential = (def->category == "residential" || def->category == "blockhouses") &&
        std::any_of(def->places.homes.begin(), def->places.homes.end(), [](auto count) { return count > 0; });
    b.cathedral = cathedralModel(identity);
    b.notreDame = identity.find("notre") != std::string::npos;
    if (b.landmark == LandmarkModel::Eiffel) {
        const float radius = (b.mesh->boundsMax.x - b.mesh->boundsMin.x) * 0.44f;
        for (int corner = 0; corner < 4; ++corner)
            b.lampAnchors.push_back({(corner & 1) ? radius : -radius, 4.0f, (corner & 2) ? radius : -radius});
        b.lampRadius = 22.0f;
    }
    if (b.arc) {
        // Modest reflected light from the illuminated stone and the pits
        // reaches the paving. Share the world's lamp field so the parvis,
        // road and objects receive it together, including distant views.
        for (float side : {-1.0f, 1.0f}) {
            for (float x : {-17.0f, 17.0f}) b.lampAnchors.push_back({x, 6.0f, side * 16});
            for (float z : {-7.0f, 7.0f}) b.lampAnchors.push_back({side * 27, 6.0f, z});
            b.lampAnchors.push_back({side * 9, 6.0f, 0});
        }
        b.lampRadius = -28.0f;
    }
    b.monument = !b.arc && b.louvre == LouvreModel::None && b.landmark == LandmarkModel::None && (identity.find("notre") != std::string::npos ||
        identity.find("louvre") != std::string::npos || identity.find("arc_of_triumph") != std::string::npos ||
        identity.find("arc_de_triomphe") != std::string::npos ||
        def->category == "monument" || def->category == "landmark");
    if (path.find("street-light") == std::string::npos && path.find("streetlight") == std::string::npos &&
        path.find("streetlamp") == std::string::npos && path.find("platformlamp") == std::string::npos &&
        path.find("railyardlamp") == std::string::npos && path.find("lightingtower") == std::string::npos &&
        path.find("apronlamp") == std::string::npos && path.find("avenue-lights") == std::string::npos) return;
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
    b.lampAnchors.push_back(b.lampAnchor);
    // Avenue lights have two arms either side of the pole, in every city.
    if (path.find("avenue-lights") != std::string::npos && low.x < -1.5f && high.x > 1.5f) {
        b.lampAnchors[0].x = low.x + 0.23f;
        b.lampAnchors.push_back({high.x - 0.23f, b.lampAnchor.y, b.lampAnchor.z});
        b.lampAnchor = b.lampAnchors.front();
    }
    b.streetLamp = true;
}

void CityRenderer::updateStreetLights() {
    if (!streetLightsDirty_ || !mapWidth_ || !mapDepth_) return;
    streetLightsDirty_ = false;
    streetLightCell_ = cellSize_ * 2;
    const int w = static_cast<int>((mapWidth_ + 1) / 2), h = static_cast<int>((mapDepth_ + 1) / 2);
    const int stride = w * 8;
    using Light = std::array<float, 4>;
    std::vector<Light> field(static_cast<std::size_t>(stride) * h);
    std::vector<float> nearest(field.size(), std::numeric_limits<float>::max());
    std::size_t lamps = 0;
    for (const Batch& b : batches_) {
        if (b.lampAnchors.empty() || b.light) continue;
        for (const Instance& instance : b.instances) for (const Vec3& anchor : b.lampAnchors) {
            if (instance.y < -1000) continue;
            const float c = std::cos(instance.yaw), s = std::sin(instance.yaw);
            const float lx = anchor.x * instance.scaleX, lz = anchor.z * instance.scaleZ;
            const Vec3 p{instance.x + lx * c + lz * s, instance.y + anchor.y, instance.z - lx * s + lz * c};
            const float radius = std::abs(b.lampRadius);
            const Light lamp{p.x, p.y, p.z, b.lampRadius};
            const Light energy = b.arc ? Light{1.0f, 0.91f, 0.77f, 0.45f} :
                                 b.lampRadius > 0 ? Light{1.0f, 0.66f, 0.32f, 1.0f} : Light{1.0f, 0.88f, 0.68f, 1.0f};
            ++lamps;
            const int x0 = std::max(0, static_cast<int>(std::floor((p.x - radius) / streetLightCell_)));
            const int x1 = std::min(w - 1, static_cast<int>(std::floor((p.x + radius) / streetLightCell_)));
            const int z0 = std::max(0, static_cast<int>(std::floor((p.z - radius) / streetLightCell_)));
            const int z1 = std::min(h - 1, static_cast<int>(std::floor((p.z + radius) / streetLightCell_)));
            for (int z = z0; z <= z1; ++z) {
                for (int x = x0; x <= x1; ++x) {
                    const float dx = (x + 0.5f) * streetLightCell_ - p.x, dz = (z + 0.5f) * streetLightCell_ - p.z;
                    const float distance = (dx * dx + dz * dz) / (radius * radius);
                    const float reach = 1.0f + streetLightCell_ * 0.707107f / radius;
                    if (distance >= reach * reach) continue;
                    const std::size_t i = static_cast<std::size_t>(z) * stride + x;
                    for (int slot = 0; slot < 4; ++slot) {
                        const std::size_t at = i + slot * w;
                        if (distance >= nearest[at]) continue;
                        for (int move = 3; move > slot; --move) {
                            nearest[i + move * w] = nearest[i + (move - 1) * w];
                            field[i + move * w] = field[i + (move - 1) * w];
                            field[i + (move + 4) * w] = field[i + (move + 3) * w];
                        }
                        nearest[at] = distance;
                        field[at] = lamp;
                        field[at + 4 * w] = energy;
                        break;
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
    hasWater_ = std::any_of(map.cells.begin(), map.cells.end(), [](const auto& cell) { return cell.water(); });
    waterSurface_.reset(map);
    waterStateTexture_ = mapTexture(GL_RGBA32F, GL_RGBA, GL_FLOAT, waterSurface_.width(), waterSurface_.depth(), waterSurface_.pixels().data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    updateWaterTerrain(map);

    std::vector<std::int16_t> heights(map.cells.size());
    std::vector<std::uint16_t> attributes(map.cells.size() * 2);
    for (std::size_t i = 0; i < map.cells.size(); ++i) {
        heights[i] = map.cells[i].height;
        attributes[i * 2] = map.cells[i].attributes;
        attributes[i * 2 + 1] = static_cast<std::uint16_t>(city.pavedMask[i] | (city.excavationMask[i] << 4));
    }
    heightTexture_ = mapTexture(GL_R16I, GL_RED_INTEGER, GL_SHORT, map.width, map.depth, heights.data());
    attributeTexture_ = mapTexture(GL_RG16UI, GL_RG_INTEGER, GL_UNSIGNED_SHORT, map.width, map.depth, attributes.data());
    heights_ = std::move(heights);
    attributes_ = std::move(attributes);
    blocksX_ = (map.width + (1u << kBlockShift) - 1) >> kBlockShift;
    blocksZ_ = (map.depth + (1u << kBlockShift) - 1) >> kBlockShift;
    dug_.assign(std::size_t(blocksX_) * blocksZ_, 0);
    earthTexture_ = textures_.get("metro/graphics/earth.dds").id;
    baseTexture_ = textures_.get("metro/graphics/base.dds").id;
    std::vector<std::string> groundPaths;
    for (const char* name : kGroundTextures) groundPaths.push_back("metro/graphics/" + std::string(name) + ".dds");
    groundTextureArray_ = textures_.array(groundPaths);
    waterTexture_ = textures_.get("metro/graphics/water-n.dds").id;
    waterTexture2_ = rippleTexture();
    const auto& skyMap = textures_.cube("textures/envmap.dds");
    skyMap_ = skyMap.target == GL_TEXTURE_CUBE_MAP ? skyMap.id : 0; // black without it

    for (std::uint32_t z = 0; z < map.depth; z += kChunkCells)
        for (std::uint32_t x = 0; x < map.width; x += kChunkCells) {
            std::int16_t low = map.cell(x, z).height, high = low;
            bool gapSurface = false;
            for (std::uint32_t j = z; j <= std::min(z + kChunkCells, map.depth - 1); ++j)
                for (std::uint32_t i = x; i <= std::min(x + kChunkCells, map.width - 1); ++i) {
                    low = std::min(low, map.cell(i, j).height);
                    high = std::max(high, map.cell(i, j).height);
                    const auto at = std::size_t(j) * map.width + i;
                    gapSurface |= (map.cells[at].coverMask() & ~(city.pavedMask[at] | city.excavationMask[at])) != 0;
                }
            const float half = kChunkCells * cellSize_ / 2, rise = static_cast<float>(high - low) * GridMap::kHeightUnit / 2;
            Chunk c;
            c.x = x;
            c.z = z;
            c.center = {static_cast<float>(x) * cellSize_ + half, static_cast<float>(low) * GridMap::kHeightUnit + rise, static_cast<float>(z) * cellSize_ + half};
            c.radius = std::sqrt(2 * half * half + rise * rise);
            c.relief = rise * 2 > cellSize_ * 0.5f;
            c.gapSurface = gapSurface;
            chunks_.push_back(c);
        }

    std::map<std::pair<const ObjectDef*, unsigned>, std::size_t> index;
    std::map<const ObjectDef*, ObjectMesh> decks;
    std::map<std::string, unsigned> foundationProfiles;
    std::vector<std::pair<std::uint32_t, std::pair<std::size_t, std::size_t>>> where; // item, batch before the erase, instance
    for (const Placement& p : city.placements) {
        // Animal markers create animated simulation agents; drawing their
        // placement too would leave a second, motionless animal at the origin.
        if (p.def->meshPath.find("/animals/") != std::string::npos && p.def->type == "GRID_ITEM_SPAWNPOINT") continue;
        const unsigned variation = p.variation && !p.def->variationMaterials[p.variation - 1].empty() ? p.variation : 0;
        // The map builds flights out of raised city-stairs pieces. Their
        // authored side faces end at local y=0; extend that edge to the quay.
        unsigned support = 0;
        if (p.def->meshPath.ends_with("/citystairs.object")) {
            float ground = p.position.y;
            const float c = std::cos(p.yaw), s = std::sin(p.yaw);
            for (const float x : {-1.5f, 1.5f}) for (const float z : {-1.5f, 1.5f})
                ground = std::min(ground, city.groundHeight(p.position.x + x * c + z * s, p.position.z - x * s + z * c));
            support = static_cast<unsigned>(std::lround((p.position.y - ground) / GridMap::kHeightUnit));
        }
        Mesh foundation;
        std::string foundationKey;
        unsigned model = variation + support * 4;
        if (p.def->covers && p.def->paved && !p.def->bridge && !p.def->tunnel) {
            auto [deck, fresh] = decks.try_emplace(p.def);
            if (fresh) {
                try { deck->second = ObjectMesh::parse(vfs_.read(p.def->meshPath)); }
                catch (const std::exception&) { /* loadMesh reports a missing mesh below */ }
            }
            const float c = std::cos(p.yaw), s = std::sin(p.yaw);
            foundation = platformFoundation(deck->second.mesh, cellSize_, [&](float x, float z) {
                x *= p.def->scaleX;
                z *= p.def->scaleZ;
                const float below = city.groundHeight(p.position.x + x * c + z * s, p.position.z - x * s + z * c) - p.position.y;
                // Bury the bottom on native half-cell levels. Tiny variations
                // in buried terrain must not create a mesh for every tile.
                const float level = cellSize_ * 0.5f;
                return below > -0.01f ? 0.0f : std::floor((below + 0.001f) / level) * level;
            });
            if (!foundation.indices.empty()) {
                // Share a mesh between platforms with the same local terrain
                // profile, while retaining each item's demolition/selection.
                foundationKey = p.def->meshPath + "#foundation";
                for (const Vertex& vertex : foundation.vertices)
                    for (const float coordinate : {vertex.position.x, vertex.position.y, vertex.position.z})
                        foundationKey += ":" + std::to_string(std::lround(coordinate * 1000));
                const auto profile = foundationProfiles.try_emplace(foundationKey, 0x100000u + static_cast<unsigned>(foundationProfiles.size()) * 4);
                model = profile.first->second + variation;
            }
        }
        const auto [it, added] = index.try_emplace({p.def, model}, batches_.size());
        if (added) {
            Batch b;
            b.mesh = loadMesh(p.def->meshPath);
            if (b.mesh && !foundationKey.empty()) {
                GpuMesh& mesh = meshes_[foundationKey];
                if (!mesh.vao) {
                    ObjectMesh object = decks.at(p.def);
                    const auto firstVertex = static_cast<std::uint32_t>(object.mesh.vertices.size());
                    const auto firstIndex = static_cast<std::uint32_t>(object.mesh.indices.size());
                    object.mesh.vertices.insert(object.mesh.vertices.end(), foundation.vertices.begin(), foundation.vertices.end());
                    for (const std::uint32_t i : foundation.indices) object.mesh.indices.push_back(firstVertex + i);
                    SubMesh part = foundation.subMeshes.front();
                    part.firstVertex = firstVertex;
                    part.firstIndex = firstIndex;
                    object.mesh.subMeshes.push_back(part);
                    for (const Vertex& v : foundation.vertices) object.boundsMin.y = std::min(object.boundsMin.y, v.position.y);
                    upload(mesh, object, object.mesh, object.mesh.vertices);
                }
                b.mesh = &mesh;
            } else if (b.mesh && support) {
                const std::string key = p.def->meshPath + "#base" + std::to_string(support);
                GpuMesh& mesh = meshes_[key];
                if (!mesh.vao) {
                    ObjectMesh object = ObjectMesh::parse(vfs_.read(p.def->meshPath));
                    const float depth = static_cast<float>(support) * GridMap::kHeightUnit;
                    for (Vertex& vertex : object.mesh.vertices)
                        if (vertex.position.y < 0.001f) vertex.position.y -= depth;
                    object.boundsMin.y -= depth;
                    upload(mesh, object, object.mesh, object.mesh.vertices);
                }
                b.mesh = &mesh;
            }
            if (b.mesh) b.parts = loadParts(*b.mesh, p.def->meshPath, p.def, variation);
            b.hiddenFar = p.def->hiddenFar;
            b.tunnel = p.def->tunnel;
            b.reach = std::hypot(static_cast<float>(p.def->width), static_cast<float>(p.def->length)) * cellSize_ / 2;
            b.kind = cullKind(p.def);
            configureStreetLamp(b, p.def);
            if (b.amusement && b.mesh) {
                const std::string path = p.def->meshPath;
                const std::string folder = parentPath(path) + "/";
                const std::string lower = toLower(path);
                const bool wheel = lower.find("ferris-wheel") != std::string::npos;
                const bool carousel = lower.find("merry-go-round") != std::string::npos;
                const bool coaster = lower.find("roller-coaster") != std::string::npos;
                const std::string name = wheel ? "ferris-wheel" : carousel ? "merry-go-round" : "roller-coaster";
                const std::string skeletonPath = folder + name + "_scene.skeleton";
                const std::string animationPath = folder + name + (carousel ? ".animation" : "_anim.animation");
                if ((wheel || carousel || coaster) && vfs_.exists(skeletonPath) && vfs_.exists(animationPath)) {
                    try {
                        ObjectMesh object = ObjectMesh::parse(vfs_.read(path));
                        auto ride = std::make_shared<Batch::RideAnimation>();
                        ride->skeleton = Skeleton::parse(vfs_.read(skeletonPath));
                        ride->animation = Animation::parse(vfs_.read(animationPath));
                        std::vector<Pose> rest;
                        for (const auto& bone : ride->skeleton.bones) rest.push_back(bone.rest);
                        ride->restMatrices = ride->skeleton.worldMatrices(rest);
                        ride->speed = carousel ? 0.25f : 1.0f;
                        const auto initial = skinVertices(object.mesh, ride->restMatrices,
                            ride->skeleton.worldMatrices(ride->animation.sample(ride->skeleton, 0)));
                        GpuMesh& mesh = meshes_[path + "#ride-dynamic"];
                        if (!mesh.vao) upload(mesh, object, object.mesh, initial);
                        ride->gpu = &mesh;
                        ride->mesh = std::move(object.mesh);
                        b.mesh = &mesh;
                        b.ride = std::move(ride);
                    } catch (const std::exception& e) {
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
    previewHeights_.clear();
    overlaid_.clear();
    for (const auto& [item, at] : where) itemInstance_[item] = {kept[at.first], at.second};
    std::erase_if(batches_, [](const Batch& b) { return !b.mesh; });

    // The lighter versions, after all the others: the places kept in itemInstance_ stay right.
    for (const auto& [key, before] : index) {
        if (key.second >= 4) continue; // supported stairs keep their generated base
        const auto light = meshes_.find(key.first->meshPath + kLightSuffix);
        if (light == meshes_.end()) continue;
        Batch b;
        b.light = true;
        b.mesh = &light->second;
        b.parts = loadParts(*b.mesh, key.first->meshPath, key.first, key.second);
        b.kind = cullKind(key.first);
        const Batch& original = batches_[kept[before]];
        b.streetLamp = original.streetLamp;
        b.landmark = original.landmark;
        b.projectorRig = original.projectorRig;
        b.amusement = original.amusement;
        b.station = original.station;
        b.cathedral = original.cathedral;
        b.notreDame = original.notreDame;
        b.lampAnchors = original.lampAnchors;
        b.monument = original.monument;
        b.arc = original.arc;
        b.louvre = original.louvre;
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
    surfaceValid_ = false;
    if (!attributeTexture_ || c[2] <= c[0] || c[3] <= c[1]) return;
    const std::uint32_t w = c[2] - c[0], h = c[3] - c[1];
    bool waterChanged = false;
    std::vector<std::uint16_t> attributes;
    attributes.reserve(std::size_t(w) * h * 2);
    for (std::uint32_t z = c[1]; z < c[3]; ++z)
        for (std::uint32_t x = c[0]; x < c[2]; ++x) {
            const std::size_t i = std::size_t(z) * city.map.width + x;
            waterChanged |= ((attributes_[i * 2] ^ city.map.cells[i].attributes) & 0x2000) != 0 ||
                            waterKinds_[i] != static_cast<std::uint8_t>(city.map.waterKind(i));
            attributes_[i * 2] = city.map.cell(x, z).attributes;
            hasWater_ = hasWater_ || city.map.cell(x, z).water();
            attributes_[i * 2 + 1] = static_cast<std::uint16_t>(city.pavedMask[i] | (city.excavationMask[i] << 4) | (attributes_[i * 2 + 1] & 0x100));
            if ((city.map.cells[i].coverMask() & ~(city.pavedMask[i] | city.excavationMask[i])) != 0) {
                const auto chunksX = (mapWidth_ + kChunkCells - 1) / kChunkCells;
                chunks_[std::size_t(z / kChunkCells) * chunksX + x / kChunkCells].gapSurface = true;
            }
            attributes.push_back(attributes_[i * 2]);
            attributes.push_back(attributes_[i * 2 + 1]);
        }
    bindTexture(0, attributeTexture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(c[0]), static_cast<GLint>(c[1]), static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RG_INTEGER,
                    GL_UNSIGNED_SHORT, attributes.data());

    // The editor's ground tools move the corners too.
    bool moved = false;
    std::vector<std::int16_t> heights;
    heights.reserve(std::size_t(w) * h);
    for (std::uint32_t z = c[1]; z < c[3]; ++z)
        for (std::uint32_t x = c[0]; x < c[2]; ++x) {
            const std::size_t i = std::size_t(z) * city.map.width + x;
            moved |= heights_[i] != city.map.cells[i].height;
            heights_[i] = city.map.cells[i].height;
            heights.push_back(heights_[i]);
        }
    if (moved || waterChanged) {
        waterSurface_.terrain(city.map);
        updateWaterTerrain(city.map);
    }
    if (!moved) return;
    bindTexture(0, heightTexture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(c[0]), static_cast<GLint>(c[1]), static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RED_INTEGER,
                    GL_SHORT, heights.data());
    for (Chunk& chunk : chunks_) {
        if (chunk.x > c[2] || chunk.z > c[3] || chunk.x + kChunkCells < c[0] || chunk.z + kChunkCells < c[1]) continue;
        std::int16_t low = heights_[std::size_t(chunk.z) * mapWidth_ + chunk.x], high = low;
        for (std::uint32_t j = chunk.z; j <= std::min(chunk.z + kChunkCells, mapDepth_ - 1); ++j)
            for (std::uint32_t i = chunk.x; i <= std::min(chunk.x + kChunkCells, mapWidth_ - 1); ++i) {
                low = std::min(low, heights_[std::size_t(j) * mapWidth_ + i]);
                high = std::max(high, heights_[std::size_t(j) * mapWidth_ + i]);
            }
        const float half = kChunkCells * cellSize_ / 2, rise = static_cast<float>(high - low) * GridMap::kHeightUnit / 2;
        chunk.center.y = static_cast<float>(low) * GridMap::kHeightUnit + rise;
        chunk.radius = std::sqrt(2 * half * half + rise * rise);
        chunk.relief = rise * 2 > cellSize_ * 0.5f;
    }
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

void CityRenderer::previewReplacements(const std::unordered_set<std::uint32_t>& items) {
    // Restore only temporarily hidden map items. Committing a stroke
    // removes its entries in hideItem before the preview is cleared.
    std::erase_if(previewHeights_, [&](const auto& saved) {
        if (items.contains(saved.first)) return false;
        const auto [batch, index] = itemInstance_.at(saved.first);
        batches_[batch].instances[index].y = saved.second;
        surfaceValid_ = shadowsValid_ = false;
        return true;
    });
    for (auto id : items) {
        const auto it = itemInstance_.find(id);
        if (it == itemInstance_.end() || previewHeights_.contains(id)) continue;
        const auto [batch, index] = it->second;
        auto& y = batches_[batch].instances[index].y;
        previewHeights_.emplace(id, y);
        y = -1e6f;
        surfaceValid_ = shadowsValid_ = false;
    }
}

void CityRenderer::hideItem(std::uint32_t item) {
    previewHeights_.erase(item);
    // Sent far below the ground, out of every view.
    if (const auto it = itemInstance_.find(item); it != itemInstance_.end() && it->second.first < batches_.size()) {
        Batch& b = batches_[it->second.first];
        b.instances[it->second.second].y = -1e6f;
        if (!b.lampAnchors.empty()) streetLightsDirty_ = true;
    }
    shadowsValid_ = false;
    surfaceValid_ = false;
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
            b.fixed = kind.fixed;
            b.kind = kind.walk ? Batch::Kind::Person : kind.fixed ? cullKind(kind.def) : kindOf(kind.def) == Batch::Kind::Other ? Batch::Kind::Vehicle : kindOf(kind.def);
            // All purchased land vehicles (including units in DLC articulated
            // buses, trams and metro trains) use the same on-board lamp flags.
            const int type = kind.def->transport;
            const bool land = (type >= 0 && type <= 2) || type == 7 ||
                (kind.def->frontOffset > 0 && (path.find("/bus") != std::string::npos ||
                 path.find("/tram") != std::string::npos || path.find("/metro") != std::string::npos));
            b.roadVehicle = b.kind == Batch::Kind::Vehicle && ((kind.def->name.starts_with("era") && !worldCabinModel(path)) || land);
            if (b.kind == Batch::Kind::Vehicle) b.classicHeadlamps = classicHeadlampProfile(path);
            b.steamLocomotive = path == kSteamLocomotiveMesh;
            b.emergencyVehicle = b.roadVehicle && (kind.def->name.ends_with("-ambulance") ||
                kind.def->name.ends_with("-fire-engine") || kind.def->name.ends_with("-police-car"));
            b.cabinKind = path.find("aircraft") != std::string::npos || type == 4 ? 1 :
                          boatModel(path) || type == 3 ? 2 : 0;
            b.publicVehicle = b.kind == Batch::Kind::Vehicle && (worldCabinModel(path) ||
                (!kind.def->name.starts_with("era") && (land || type == 3 || type == 4)));
            b.reach = std::hypot(static_cast<float>(kind.def->width), static_cast<float>(kind.def->length)) * cellSize_ / 2;
            if (kind.walk) {
                GpuMesh& g = meshes_[path + "#" + kind.walk->animation + "#" + std::to_string(kind.walk->frames.size()) + "#" + std::to_string(frame)];
                if (!g.vao) upload(g, kind.walk->mesh, kind.walk->mesh.mesh, kind.walk->frames[frame]);
                b.mesh = &g;
                b.parts = frame ? batches_.back().parts : loadParts(g, path, kind.def, 0);
            } else {
                if (kind.mesh && !meshes_.contains(path) && !kind.mesh->mesh.indices.empty())
                    upload(meshes_[path], *kind.mesh, kind.mesh->mesh, kind.mesh->mesh.vertices);
                if (kind.motion && kind.motion->adaptedTramDoors) {
                    auto& g = meshes_[path + "#tram-doors-rest"];
                    if (!g.vao) upload(g, kind.motion->mesh, kind.motion->mesh.mesh, kind.motion->mesh.mesh.vertices);
                    b.mesh = &g;
                } else b.mesh = loadMesh(path);
                if (b.mesh) b.parts = loadParts(*b.mesh, path, kind.def, 0);
                configureStreetLamp(b, kind.def);
                if (b.emergencyVehicle && b.mesh) configureEmergencyVehicle(b, path);
                if (b.streetLamp) b.kind = Batch::Kind::Other;
            }
            batches_.push_back(std::move(b)); // kept without a mesh, agents count on the position
        }
        // The poses of a vehicle's skeleton: the same model, other vertices.
        if (kind.motion && !kind.walk) {
            const Batch rest = batches_.back();
            for (std::size_t frame = 0; frame < kind.motion->frames.size(); ++frame) {
                Batch b = rest;
                if (rest.mesh) {
                    GpuMesh& g = meshes_[path + "#pose" + std::to_string(frame)];
                    if (!g.vao) upload(g, kind.motion->mesh, kind.motion->mesh.mesh, kind.motion->frames[frame]);
                    b.mesh = &g;
                }
                batches_.push_back(std::move(b));
            }
        }
    }
}

void CityRenderer::setAgents(const std::vector<Agent>& agents) {
    std::vector<std::array<float, 5>> lamps;
    boatWakes_.clear();
    sprays_.clear();
    for (Batch& b : batches_)
        if (b.agents) b.instances.clear();
    for (const Agent& a : agents) {
        if (a.wake > 0.01f) {
            const float stern = std::max(0.0f, a.rear * 0.7f);
            boatWakes_.push_back({a.position.x + std::sin(a.yaw) * stern, a.position.z + std::cos(a.yaw) * stern, a.yaw, a.wake});
        }
        if (a.kind >= agentBatch_.size()) continue;
        const std::size_t i = agentBatch_[a.kind] + a.frame;
        if (i < batches_.size() && batches_[i].mesh) {
            auto& instances = batches_[i].instances;
            instances.push_back({a.position.x, a.position.y, a.position.z, a.yaw, 1, 1, a.pitch, a.tint.x + (a.marked ? kMark : 0), a.tint.y, a.tint.z});
            if (a.previewRail) {
                auto& colour = instances.back().overlay;
                colour[0] = 0.1f; colour[1] = 0.85f; colour[2] = 1.f; colour[3] = 0.8f;
            }
            instances.back().lights = static_cast<float>(a.lights);
            if (batches_[i].roadVehicle && a.speed > 3.0f) {
                const Vec3 bounds = batches_[i].mesh->boundsMax - batches_[i].mesh->boundsMin;
                const float halfTrack = std::clamp(bounds.x * 0.38f, 0.45f, 1.15f);
                const float axle = std::max(0.35f, a.rear * 0.72f) * (a.backwards ? -1.0f : 1.0f);
                const float seed = static_cast<float>((a.effectId * 1664525u + 1013904223u) & 65535u);
                sprays_.push_back({a.position.x, a.position.y, a.position.z, a.yaw + (a.backwards ? kPi : 0.0f), a.speed, axle, halfTrack, seed, a.pitch});
            }
            (void)a.companyPaint; // painted as any tint: colorize.fragment multiplies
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
    ObjectDef preview;
    preview.name = meshPath;
    preview.meshPath = meshPath;
    preview.type = "GRID_ITEM_BUILDING";
    b.parts = loadParts(*mesh, meshPath, &preview, 0);
    configureStreetLamp(b, &preview);
    b.kind = Batch::Kind::Building;
    const bool vehicle = meshPath.find("/vehicles/") != std::string::npos || meshPath.find("/vehiclepack") != std::string::npos;
    if (vehicle) {
        const bool land = meshPath.find("/bus") != std::string::npos || meshPath.find("/tram") != std::string::npos ||
                          meshPath.find("/metro") != std::string::npos;
        b.kind = Batch::Kind::Vehicle;
        b.roadVehicle = land || (meshPath.find("/era") != std::string::npos && !worldCabinModel(meshPath));
        b.cabinKind = meshPath.find("aircraft") != std::string::npos ? 1 :
                      boatModel(meshPath) ? 2 : 0;
        b.publicVehicle = land || meshPath.find("/waterbus") != std::string::npos || worldCabinModel(meshPath);
        b.classicHeadlamps = classicHeadlampProfile(meshPath);
        b.steamLocomotive = meshPath == kSteamLocomotiveMesh;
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
    bindTexture(kShadowUnit, noShadows_);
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
    shader.set("uHdr", options.hdr && targetHdr_ ? 1 : 0);
    int arcs = 0;
    if (options.atmosphere.windows && options.light.darkness > 0.0f && !options.underground && options.objects) {
        for (const Batch& b : batches_) {
            if (!b.arc || b.light) continue;
            for (const Instance& instance : b.instances) {
                if (instance.y < -1000 || arcs >= 4) continue;
                const std::string index = "[" + std::to_string(arcs++) + "]";
                shader.set(("uArcGroundOrigin" + index).c_str(), instance.x, instance.y, instance.z, instance.yaw);
                shader.set(("uArcGroundScale" + index).c_str(), Vec2{instance.scaleX, instance.scaleZ});
            }
        }
    }
    shader.set("uArcGroundCount", arcs);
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
    shader.set("uWaterWind", a.wind);
    shader.set("uLiveSky", a.sky ? 1 : 0);
    shader.set("uSkyZenith", a.zenith);
    shader.set("uSkySun", a.sunDirection);
    shader.set("uSkyStorm", a.heavy);
    shader.set("uSkyPrecip", std::max(a.rain, a.snow));
    shader.set("uCloudCover", a.clouds);
    shader.set("uSkyMist", a.mist);
    shader.set("uSkyWind", a.wind);
    shader.set("uWet", a.wetness);
    shader.set("uPuddles", a.puddles);
    shader.set("uHeavy", a.heavy);
    shader.set("uFlash", a.flash);
    const bool surfaceMap = surfaceValid_ && surfaceInfo_ && (a.wetness > 0.001f || a.puddles > 0.001f);
    shader.set("uSurfaceMapOn", surfaceMap ? 1 : 0);
    shader.set("uSurfaceMap", kSurfaceUnit);
    shader.set("uSurfaceMatrix", surfaceMatrix_);
    bindTexture(kSurfaceUnit, surfaceMap ? surfaceInfo_ : textures_.white().id);
    shader.set("uSurfaceRain", a.rain);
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

void CityRenderer::drawTerrain(const Camera& camera, const Frustum& frustum, RenderStats& stats, bool fillGaps) {
    // One sampler for all ground materials leaves room for per-fragment
    // street lighting within OpenGL 4.1's sixteen-sampler guarantee.
    bindTexture(0, attributeTexture_);
    terrainShader_.set("uAttributes", 0);
    gl::ActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, groundTextureArray_);
    terrainShader_.set("uGround", 1);
    bindTexture(2, baseTexture_);
    terrainShader_.set("uFoundationTexture", 2);
    bindTexture(kShadowUnit + 1, heightTexture_);
    terrainShader_.set("uHeight", kShadowUnit + 1);
    terrainShader_.set("uCellSize", cellSize_);
    terrainShader_.set("uFillGaps", fillGaps ? 1 : 0);
    gl::BindVertexArray(terrainVao_);
    if (!fillGaps) {
        glEnable(GL_POLYGON_OFFSET_FILL); // objects win over ground at the same height
        glPolygonOffset(1, 1);
    }
    for (const bool foundation : {false, true}) {
        if (fillGaps && foundation) break;
        terrainShader_.set("uFoundation", foundation ? 1 : 0);
        for (const Chunk& c : chunks_) {
            if (fillGaps && !c.gapSurface) continue;
            if (!frustum.sphereVisible(c.center, c.radius)) continue;
            const float distance = length(c.center - camera.eye()) - c.radius;
            // Coarse triangles bridge across the narrow quay and smear its
            // retaining wall into the water. Keep relief at cell resolution.
            const TerrainLod& lod = terrainLods_[c.relief || distance < 700 ? 0 : distance < 1600 ? 1 : 2];
            terrainShader_.set("uChunk", Vec2{static_cast<float>(c.x), static_cast<float>(c.z)});
            glDrawElements(GL_TRIANGLES, lod.count, GL_UNSIGNED_SHORT, bufferOffset(static_cast<std::size_t>(lod.offset) * 2));
            ++stats.drawCalls;
            stats.triangles += static_cast<std::size_t>(lod.count) / 3;
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
}

float CityRenderer::lid(float x, float z) const {
    // The ground, or over a river the water's surface.
    const float ground = surface(x, z);
    if (attributes_.empty()) return ground;
    const auto at = [](float v, std::uint32_t n) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, static_cast<float>(n - 1))); };
    const std::uint16_t a = attributes_[(std::size_t(at(z / cellSize_, mapDepth_)) * mapWidth_ + at(x / cellSize_, mapWidth_)) * 2];
    return a & 0x2000 ? std::max(ground, static_cast<float>(GridMap::kWaterLevel) * GridMap::kHeightUnit) : ground;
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

void CityRenderer::updateWaterTerrain(const GridMap& map) {
    if (waterExposureTexture_) glDeleteTextures(1, &waterExposureTexture_);
    std::vector<std::array<float, 2>> conditions(waterSurface_.exposure().size());
    for (std::size_t i = 0; i < conditions.size(); ++i)
        conditions[i] = {waterSurface_.exposure()[i], waterSurface_.openWater()[i]};
    waterExposureTexture_ = mapTexture(GL_RG16F, GL_RG, GL_FLOAT, waterSurface_.width(), waterSurface_.depth(), conditions.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    waterKinds_.resize(map.cells.size());
    for (std::size_t i = 0; i < waterKinds_.size(); ++i) waterKinds_[i] = static_cast<std::uint8_t>(map.waterKind(i));
    if (waterKindTexture_) glDeleteTextures(1, &waterKindTexture_);
    waterKindTexture_ = mapTexture(GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE, map.width, map.depth, waterKinds_.data());
    bindTexture(6, waterStateTexture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, waterSurface_.width(), waterSurface_.depth(), GL_RGBA, GL_FLOAT, waterSurface_.pixels().data());
}

void CityRenderer::drawWater(float seconds, bool underground, const Camera&, RenderStats& stats) {
    if (!hasWater_ || !waterStateTexture_) return;
    bindTexture(0, waterTexture_);
    waterShader_.set("uWaves", 0);
    bindTexture(3, waterTexture2_);
    waterShader_.set("uWaves2", 3);
    gl::ActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_CUBE_MAP, skyMap_);
    waterShader_.set("uSkyMap", 4);
    bindTexture(5, heightTexture_);
    waterShader_.set("uHeight", 5);
    waterShader_.set("uWaterUnits", kWaterUnits);
    bindTexture(2, reflectionActive_ ? reflectionTexture_ : textures_.white().id);
    waterShader_.set("uReflection", 2);
    waterShader_.set("uHasReflection", reflectionActive_ && !underground ? 1 : 0);
    waterShader_.set("uReflectionProjection", reflectionProjection_);
    bindTexture(1, attributeTexture_);
    waterShader_.set("uAttributes", 1);
    waterShader_.set("uCellSize", cellSize_);
    waterShader_.set("uUnderground", underground ? 1 : 0);
    waterShader_.set("uTime", seconds);
    bindTexture(6, waterStateTexture_);
    waterShader_.set("uWaterState", 6);
    bindTexture(7, waterKindTexture_);
    waterShader_.set("uWaterKinds", 7);
    bindTexture(8, waterExposureTexture_);
    waterShader_.set("uWaterExposure", 8);
    waterShader_.set("uWaterSpacing", waterSurface_.spacing());
    const int gridX = waterSurface_.width() / 2;
    const int gridZ = waterSurface_.depth() / 2;
    waterShader_.set("uWaterGrid", Vec2{static_cast<float>(gridX), static_cast<float>(gridZ)});
    waterShader_.set("uWeatherTime", seconds);
    waterShader_.set("uLevel", static_cast<float>(GridMap::kWaterLevel) * GridMap::kHeightUnit);
    waterShader_.set("uSize", Vec2{static_cast<float>(mapWidth_) * cellSize_, static_cast<float>(mapDepth_) * cellSize_});
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl::BindVertexArray(terrainVao_); // the vertices come from gl_VertexID
    glDrawArrays(GL_TRIANGLES, 0, gridX * gridZ * 6);
    stats.triangles += static_cast<std::size_t>(gridX) * gridZ * 2;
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
            // People need a lower cutoff than buses: at the vehicle cutoff a
            // person vanishes while still several pixels tall. Use the same
            // stable bounds throughout the complete walking cycle.
            const float agentMinimum = b.kind == Batch::Kind::Person && view.eye ? view.minimumAgent * 0.25f : view.minimumAgent;
            const float smallest = b.agents && !b.fixed ? agentMinimum :
                structural && view.minimumStructural >= 0 ? view.minimumStructural * (b.kind == Batch::Kind::Way ? 0.55f : 1.0f) : view.minimumSize;
            std::vector<Instance>* light = b.lightBatch ? &batches_[b.lightBatch].instances : nullptr;
            if (view.underground && !b.agents && !b.tunnel) continue;
            const float minimumSquared = smallest * smallest;
            const float lightSquared = view.lightDistance * view.lightDistance;
            const Vec3 local = b.mesh->center;
            const float offset = std::sqrt(local.x * local.x + local.z * local.z);
            for (std::size_t index = 0; index < b.instances.size(); ++index) {
                const Instance& i = b.instances[index];
                if (i.y < -1e5f) continue;
                // Underground, of what moves: tunnel pieces and what is clearly below the ground.
                if (view.underground && b.agents && !b.tunnel && i.y > surface(i.x, i.z) - 2) continue;
                // Keep static tunnel interiors: they are visible through the
                // excavated portal even when their entire bounds are buried.
                // Terrain and the river bed provide their depth occlusion.
                // Moving agents below the surface can still be omitted.
                if (!view.underground && b.agents && !b.tunnel && i.y < lid(i.x, i.z) - 2.5f &&
                    (b.agents || i.y + b.mesh->boundsMax.y < lid(i.x, i.z) - 0.25f))
                    continue;
                Vec3 center;
                float radius;
                if (index < b.staticBounds.size()) {
                    center = b.staticBounds[index].center;
                    radius = b.staticBounds[index].radius;
                } else {
                    const float scale = std::max(1.0f, std::max(i.scaleX, i.scaleZ));
                    // Out of sight whichever way it is turned: most of what moves.
                    if (!view.frustum.sphereVisible({i.x, i.y + local.y, i.z}, b.mesh->radius * scale + offset)) continue;
                    const float c = std::cos(i.yaw), sn = std::sin(i.yaw);
                    center = {i.x + local.x * c + local.z * sn, i.y + local.y, i.z - local.x * sn + local.z * c};
                    radius = b.mesh->radius * scale;
                }
                const Vec3 d = view.eye ? center - *view.eye : Vec3{1, 0, 0};
                const float squared = dot(d, d);
                if (radius * radius < minimumSquared * squared || !view.frustum.sphereVisible(center, radius)) continue;
                const bool distant = (light || b.hiddenFar) && squared >= lightSquared;
                if (!distant) visible_.push_back(i);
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

static void setRotors(const Shader& shader, const RotorRig* rig) {
    shader.set("uRotors", rig ? 1 : 0);
    if (!rig) return;
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& shaft = rig->shafts[i];
        const Vec3 p = shaft.pivot;
        shader.set(i ? "uHub1" : "uHub0", p.x, p.y, p.z, shaft.radiansPerSecond);
        shader.set(i ? "uAxis1" : "uAxis0", shaft.axis);
    }
}

void CityRenderer::drawCasters(RenderStats& stats, float seconds) {
    glViewport(0, 0, shadowSize_, shadowSize_);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 2);
    shadowShader_.use();
    shadowShader_.set("uTime", seconds);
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
            setRotors(shadowShader_, part.rotors.get());
            shadowShader_.set("uTree", part.seasonalLeaves && !part.winterCanopy ? 1 : 0);
            shadowShader_.set("uTinted", part.tinted ? 1 : 0);
            shadowShader_.set("uAlphaTest", part.alphaTest ? 1 : 0);
            shadowShader_.set("uSwapUv", part.swapUv ? 1 : 0);
            gl::DrawElementsInstanced(GL_TRIANGLES, part.count, GL_UNSIGNED_INT, bufferOffset(std::size_t(part.first) * 4), static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
}

namespace {
constexpr int kSurfaceSize = 1024;      ///< texels a side: half a metre each
constexpr float kSurfaceReach = 256.0f; ///< metres from the centre to a side
} // namespace

void CityRenderer::updateSurfaceMap(const Camera& camera, RenderStats& stats) {
    if (!surfaceTarget_) {
        glGenTextures(1, &surfaceTexture_);
        glBindTexture(GL_TEXTURE_2D, surfaceTexture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, kSurfaceSize, kSurfaceSize, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl::GenRenderbuffers(1, &surfaceDepth_);
        gl::BindRenderbuffer(GL_RENDERBUFFER, surfaceDepth_);
        gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_DEPTH_COMPONENT24, kSurfaceSize, kSurfaceSize);
        gl::GenFramebuffers(1, &surfaceTarget_);
        gl::BindFramebuffer(GL_FRAMEBUFFER, surfaceTarget_);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, surfaceTexture_, 0);
        gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, surfaceDepth_);
        if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) log::warning("the wet ground has no surface map on this graphics driver");
        glGenTextures(1, &surfaceInfo_);
        glBindTexture(GL_TEXTURE_2D, surfaceInfo_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kSurfaceSize, kSurfaceSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl::GenFramebuffers(1, &surfaceInfoTarget_);
        gl::BindFramebuffer(GL_FRAMEBUFFER, surfaceInfoTarget_);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, surfaceInfo_, 0);
        surfaceValid_ = false;
    }
    const Vec3 d = camera.target - surfaceCentre_;
    if (surfaceValid_ && d.x * d.x + d.z * d.z < 96.0f * 96.0f) return;
    surfaceValid_ = true;
    // On whole texels, so that the map does not shift under a moving camera.
    const float texel = 2 * kSurfaceReach / kSurfaceSize;
    surfaceCentre_ = {std::round(camera.target.x / texel) * texel, 0, std::round(camera.target.z / texel) * texel};
    surfaceMatrix_ = Mat4::orthographic(kSurfaceReach, kSurfaceReach, 0, 3000) *
                     Mat4::lookAt(surfaceCentre_ + Vec3{0, 1500, 0}, surfaceCentre_, Vec3{0, 0, -1});
    View view{Frustum(surfaceMatrix_)};
    view.agents = false;
    view.minimumSize = 0;
    RenderStats unused;
    cull(view, unused);
    gl::BindFramebuffer(GL_FRAMEBUFFER, surfaceTarget_);
    glViewport(0, 0, kSurfaceSize, kSurfaceSize);
    glClearColor(0, 0, 0, 0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    surfaceShader_.use();
    surfaceShader_.set("uViewProjection", surfaceMatrix_);
    surfaceShader_.set("uDiffuse", 0);
    surfaceShader_.set("uSway", 0.0f);
    for (const Batch& b : batches_) {
        if (!b.visible || b.kind != Batch::Kind::Way) continue;
        bindInstances(b);
        for (const Part& part : b.parts) {
            if (part.pass != Part::Pass::Opaque || !part.surface) continue;
            if (part.alphaTest) bindTexture(0, part.diffuse);
            surfaceShader_.set("uSurfaceClass", part.surface);
            surfaceShader_.set("uAlphaTest", part.alphaTest ? 1 : 0);
            surfaceShader_.set("uSwapUv", part.swapUv ? 1 : 0);
            gl::DrawElementsInstanced(GL_TRIANGLES, part.count, GL_UNSIGNED_INT, bufferOffset(std::size_t(part.first) * 4), static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
    }
    // The distances to the kerb, once for the whole map.
    gl::BindFramebuffer(GL_FRAMEBUFFER, surfaceInfoTarget_);
    glDisable(GL_DEPTH_TEST);
    surfaceBakeShader_.use();
    surfaceBakeShader_.set("uClasses", 0);
    surfaceBakeShader_.set("uUvPerMetre", 0.5f / kSurfaceReach);
    bindTexture(0, surfaceTexture_);
    gl::BindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ++stats.drawCalls;
    glEnable(GL_DEPTH_TEST);
}

GLuint CityRenderer::updateShadows(const Camera& camera, const RenderOptions& options, RenderStats& stats, float seconds) {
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
        drawCasters(stats, seconds);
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
    drawCasters(stats, seconds);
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
    objectShader_.set("uSignMask", 6);
    objectShader_.set("uPaintMask", 7);
    for (std::size_t i = 0; i < kSteamCabinWindows.size(); ++i) {
        const auto& pane = kSteamCabinWindows[i];
        objectShader_.set(("uSteamCabinWindows[" + std::to_string(i) + "]").c_str(), pane[0], pane[1], pane[2], pane[3]);
    }
    // Materials frequently share textures. Track bindings for this pass only,
    // since the terrain, UI and texture loader use the same context.
    std::array<GLuint, 8> bound;
    bound.fill(std::numeric_limits<GLuint>::max());
    const auto bind = [&](int unit, GLuint texture) {
        if (bound[unit] == texture) return;
        bindTexture(unit, texture);
        bound[unit] = texture;
    };
    for (int unit = 2; unit <= 7; ++unit) bind(unit, textures_.white().id);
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
        objectShader_.set("uBuildingSurface", b.kind == Kind::Building ? 1 : 0);
        const bool windows = a.windows && (b.kind == Kind::Building || b.station || b.cathedral);
        const bool road = a.headlights && b.roadVehicle;
        objectShader_.set("uSteamCabin", a.headlights && b.steamLocomotive ? 1 : 0);
        const bool headlamps = a.headlights && (b.roadVehicle || b.classicHeadlamps[3] > 0);
        const bool nativeLamps = std::any_of(b.parts.begin(), b.parts.end(), [](const Part& p) { return p.illumination != 0; });
        const bool fixture = a.windows && b.streetLamp && !nativeLamps &&
                             std::none_of(b.parts.begin(), b.parts.end(), [](const Part& p) { return p.pass == Pass::Additive; });
        objectShader_.set("uStreetFixture", fixture ? 1 : 0);
        objectShader_.set("uCathedral", a.windows && b.cathedral ? 1 : 0);
        objectShader_.set("uNotreDame", b.notreDame ? 1 : 0);
        objectShader_.set("uCabinKind", b.cabinKind);
        objectShader_.set("uStation", a.windows && b.station ? 1 : 0);
        if (a.windows && b.station) {
            const Vec3 extent = b.mesh->boundsMax - b.mesh->boundsMin;
            const bool alongX = extent.x >= extent.z;
            objectShader_.set("uStationAxis", alongX ? Vec2{1, 0} : Vec2{0, 1});
            objectShader_.set("uStationLamp", Vec2{std::min(4.0f, (alongX ? extent.z : extent.x) * 0.25f),
                                                      b.mesh->boundsMin.y + std::min(3.8f, std::max(2.5f, extent.y * 0.8f))});
        }
        objectShader_.set("uMonument", a.windows && b.monument ? 1 : 0);
        objectShader_.set("uArc", b.arc ? 1 : 0);
        objectShader_.set("uLouvrePyramid", a.windows && b.louvre == LouvreModel::Pyramid ? 1 : 0);
        objectShader_.set("uBigBenClock", a.windows && b.landmark == LandmarkModel::Westminster &&
                          b.mesh->boundsMax.y > 90.0f && b.mesh->boundsMax.x - b.mesh->boundsMin.x < 30.0f ? 1 : 0);
        objectShader_.set("uAmusement", a.windows && b.amusement ? 1 : 0);
        objectShader_.set("uEiffel", b.landmark == LandmarkModel::Eiffel && a.landmarkLight > 0 ? 1 : 0);
        objectShader_.set("uLandmark", a.landmarkLight > 0 ? static_cast<int>(b.landmark) : 0);
        if (b.landmark != LandmarkModel::None || b.arc) {
            objectShader_.set("uLandmarkLight", a.landmarkLight);
            objectShader_.set("uNewYear", a.newYear ? 1 : 0);
            objectShader_.set("uLandmarkTop", b.mesh->boundsMax.y);
        }
        setLandmarkProjectors(b, a.landmarkLight > 0 && options.light.darkness > 0.0f);
        objectShader_.set("uWindowShare", b.landmark == LandmarkModel::Buckingham ? std::min(a.windowShare, 0.72f) : a.windowShare);
        objectShader_.set("uResidential", b.residential ? 1 : 0);
        objectShader_.set("uWindowParty", a.windowParty);
        objectShader_.set("uWindowNight", a.windowNight);
        if (fixture) {
            objectShader_.set("uLampAnchor", b.lampAnchor);
            objectShader_.set("uDoubleLamp", b.lampAnchors.size() > 1 ? 1 : 0);
            objectShader_.set("uLampAnchorSecond", b.lampAnchors.back());
            objectShader_.set("uLampRadius", b.lampRadius);
        }
        objectShader_.set("uRoadVehicle", road ? 1 : 0);
        objectShader_.set("uTransitVehicle", road && b.publicVehicle && b.cabinKind == 0 ? 1 : 0);
        objectShader_.set("uVehicleSurface", b.kind == Kind::Vehicle ? 1 : 0);
        objectShader_.set("uEmergencyVehicle", b.emergencyVehicle ? 1 : 0);
        objectShader_.set("uVintageFireEngine", b.vintageFireEngine ? 1 : 0);
        objectShader_.set("uClassicHeadlamps", b.classicHeadlamps[0], b.classicHeadlamps[1], b.classicHeadlamps[2], b.classicHeadlamps[3]);
        objectShader_.set("uBeaconRotating", b.rotatingBeacon ? 1 : 0);
        objectShader_.set("uEmissionScale", a.windows || a.headlights ? options.light.darkness : 1.0f);
        if (b.emergencyVehicle || headlamps || (a.headlights && b.publicVehicle)) {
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
            objectShader_.set("uSurfaceClass", b.kind == Kind::Way ? part.surface : 0);
            if (windows && !part.windowSpecular.empty()) {
                if (!part.windows) {
                    gl::ActiveTexture(GL_TEXTURE0);
                    using Profile = TextureCache::WindowProfile;
                    const auto profile = b.cathedral ? Profile::Stained : b.station ? Profile::Station : Profile::Building;
                    part.windows = textures_.buildingWindows(part.windowSpecular, part.windowThreshold, profile);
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
            if (options.surfaceDetail && part.specular) maps |= 2;
            if ((options.surfaceDetail || b.louvre == LouvreModel::Pyramid) && part.specular) bind(3, part.specular);
            if (part.illumination) maps |= 4, bind(4, part.illumination);
            const bool glass = windows && part.windows != 0;
            if (glass) bind(5, part.windows);
            const bool sign = a.windows && part.signMask && options.light.darkness > 0;
            if (sign) bind(6, part.signMask);
            objectShader_.set("uSignStyle", sign ? part.signStyle : 0);
            setRotors(objectShader_, part.rotors.get());
            objectShader_.set("uSignFrameRate", a.windows ? part.signFrameRate : 0.0f);
            const bool vehicleFallback = headlamps && !part.illumination && (part.specular || b.classicHeadlamps[3] > 0) && options.light.darkness > 0;
            const bool cabinFallback = a.headlights && b.publicVehicle && !part.illumination && part.specular && options.light.darkness > 0;
            if (vehicleFallback || cabinFallback) bind(3, part.specular ? part.specular : textures_.white().id);
            objectShader_.set("uWindows", glass ? 1 : 0);
            objectShader_.set("uVehicleFallback", vehicleFallback ? 1 : 0);
            objectShader_.set("uHeadlampUv", part.headlampUv[0], part.headlampUv[1], part.headlampUv[2], part.headlampUv[3]);
            objectShader_.set("uHeadlampUv2", part.headlampUv2[0], part.headlampUv2[1], part.headlampUv2[2], part.headlampUv2[3]);
            objectShader_.set("uCabinFallback", cabinFallback ? 1 : 0);
            objectShader_.set("uMaps", maps);
            objectShader_.set("uGlow", part.pass == Pass::Additive ? 1 : 0);
            objectShader_.set("uAlphaTest", part.alphaTest ? 1 : 0);
            objectShader_.set("uSwapUv", part.swapUv ? 1 : 0);
            objectShader_.set("uOpacity", part.opacity);
            objectShader_.set("uColor", part.color);
            objectShader_.set("uTree", part.seasonalLeaves ? 1 : 0);
            objectShader_.set("uWinterCanopy", part.winterCanopy ? 1 : 0);
            objectShader_.set("uTinted", part.tinted ? 1 : 0);
            if (part.paintMask) bind(7, part.paintMask);
            objectShader_.set("uPaintInNormal", part.paintMask ? 1 : 0);
            gl::DrawElementsInstanced(GL_TRIANGLES, part.count, GL_UNSIGNED_INT, bufferOffset(std::size_t(part.first) * 4), static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

void CityRenderer::drawScene(const Camera& camera, float aspect, float seconds, const RenderOptions& given, GLuint shadowMap, RenderStats& stats) {
    // Under the ground it is always night for the lamps: the stations, the
    // tunnels and the trains are lit whatever the hour.
    RenderOptions underground;
    if (given.underground) {
        underground = given;
        underground.light.darkness = 1;
        // No rain, wet ground or snow reaches the tunnels.
        underground.atmosphere.wetness = 0;
        underground.atmosphere.rain = 0;
        underground.atmosphere.snowCover = 0;
    }
    const RenderOptions& options = given.underground ? underground : given;
    const bool things = options.objects || options.agents;
    updateEmergencyLights(camera, seconds, options);
    const bool shadow = shadowMap != 0;
    // Underground the roads and buildings are not drawn, and the ground has
    // holes where they cover whole cells (GSystem.dll FUN_100d6ab0, cells with
    // the four quarters 0xf00 covered): through them shows the viewport's
    // clear colour, MAIN.$viewport.clearColor = 0xFF373028 (engine.script),
    // a dark earth brown, not the sky.
    const Vec3 sky = options.underground ? Vec3{0x37 / 255.0f, 0x30 / 255.0f, 0x28 / 255.0f} : options.light.fogColor;
    if (options.atmosphere.windows && options.light.darkness > 0 && !options.underground) updateStreetLights();
    glClearColor(sky.x, sky.y, sky.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (options.atmosphere.sky && !options.underground) drawSky(camera, aspect, seconds, options);
    // The driver checks the depth sampler even when uShadows is off.
    bindTexture(kShadowUnit, shadow ? shadowMap : noShadows_);
    glPolygonMode(GL_FRONT_AND_BACK, options.wireframe ? GL_LINE : GL_FILL);

    const Mat4 vp = camera.viewProjection(aspect);
    const Frustum frustum(vp);
    if (options.terrain && !chunks_.empty()) {
        setCommon(terrainShader_, vp, camera, options, shadow);
        terrainShader_.set("uUnderground", options.underground ? 1 : 0);
        terrainShader_.set("uWeatherTime", seconds);
        drawTerrain(camera, frustum, stats);
        if (options.underground && earthCount_) {
            setCommon(earthShader_, vp, camera, options, false);
            drawEarth(stats);
        }
    }
    if (things) {
        setCommon(objectShader_, vp, camera, options, shadow);
        objectShader_.set("uTime", seconds);
        objectShader_.set("uWeatherTime", seconds);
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
    if (options.terrain && options.objects && !options.underground && !options.wireframe && !chunks_.empty()) {
        // Only pixels whose depth is still clear can show the sky through a
        // covered surface. Fill those pixels at the far plane after opaque
        // objects, preserving their geometry and the real tunnel openings.
        setCommon(terrainShader_, vp, camera, options, shadow);
        terrainShader_.set("uUnderground", 0);
        terrainShader_.set("uWeatherTime", seconds);
        glDepthFunc(GL_EQUAL);
        glDepthMask(GL_FALSE);
        drawTerrain(camera, frustum, stats, true);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
    }
    if (options.water && !chunks_.empty()) {
        setCommon(waterShader_, vp, camera, options, shadow);
        drawWater(seconds, options.underground, camera, stats);
    }
    if (things) {
        objectShader_.use();
        drawObjects(true, options, stats);
    }
    drawLinePaths(camera, vp, seconds, options, stats);
    if (things) {
        drawLampHalos(camera, vp, options, stats);
        drawLandmarkEffects(camera, vp, seconds, options, stats);
    }
    if (!options.underground) drawSpray(camera, vp, seconds, options, stats);
    if (things && !options.underground && options.agents) drawParticles(camera, vp, options, stats);
    if (!options.underground) drawPrecipitation(camera, vp, seconds, options, stats);
    applyLandmarkGlow(options, stats);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    gl::BindVertexArray(0);
    gl::ActiveTexture(GL_TEXTURE0);

}

CityRenderer::Batch::Kind CityRenderer::kindOf(const ObjectDef* def) {
    if (!def) return Batch::Kind::Other;
    const std::string& t = def->type;
    if (t == "GRID_ITEM_TREE") return Batch::Kind::Tree;
    if (t == "GRID_ITEM_BUILDING") return Batch::Kind::Building;
    for (const char* way : {"ROAD", "TRACK", "RAMP", "BRIDGE", "STOP", "PATH", "ALLEY", "PAVEMENT", "CROSSING"})
        if (t.find(way) != std::string::npos) return Batch::Kind::Way;
    return Batch::Kind::Other;
}

CityRenderer::Batch::Kind CityRenderer::cullKind(const ObjectDef* def) {
    const Batch::Kind k = kindOf(def);
    if (k != Batch::Kind::Other || !def) return k;
    const std::string& t = def->type;
    if (t.ends_with("_TRAM") || t == "GRID_ITEM_GROUND_METRO" || t == "GRID_ITEM_SUBWAY_METRO" || t == "GRID_ITEM_ELEVATED_METRO") return Batch::Kind::Way;
    return k;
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
    skyShader_.set("uSkyZenith", a.zenith);
    skyShader_.set("uSkySun", a.sunDirection);
    skyShader_.set("uCloudCover", a.clouds);
    skyShader_.set("uSkyPrecip", std::max(a.rain, a.snow));
    skyShader_.set("uSkyStorm", a.heavy);
    skyShader_.set("uSkyMist", a.mist);
    skyShader_.set("uFlash", a.flash);
    skyShader_.set("uWeatherTime", seconds);
    skyShader_.set("uSkyWind", a.wind);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    gl::BindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    gl::BindVertexArray(0);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void CityRenderer::applyLandmarkGlow(const RenderOptions& options, RenderStats& stats) {
    // The HDR final pass already supplies the optical bloom. Doubling it
    // here would veil the Arc's newly shadowed stone and its surroundings.
    if (options.hdr && targetHdr_) return;
    if (options.light.darkness <= 0.0f || options.underground || options.wireframe) return;
    const bool monument = options.atmosphere.landmarkLight > 0 && std::any_of(batches_.begin(), batches_.end(), [](const Batch& b) {
        return b.landmark != LandmarkModel::None && b.visible;
    });
    const bool signs = options.atmosphere.windows && std::any_of(batches_.begin(), batches_.end(), [](const Batch& b) {
        return b.visible && std::any_of(b.parts.begin(), b.parts.end(), [](const Part& p) { return p.signMask != 0; });
    });
    if (!monument && !signs) return;
    GLint viewport[4], target;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    const int w = viewport[2], h = viewport[3];
    // A multisampled picture is only copied into the same format.
    const bool hdr = targetHdr_ && static_cast<GLuint>(target) == target_;
    if (w != glowWidth_ || h != glowHeight_ || hdr != glowHdr_) {
        glowWidth_ = w;
        glowHeight_ = h;
        glowHdr_ = hdr;
        if (glowTarget_) gl::DeleteFramebuffers(1, &glowTarget_);
        if (glowTexture_) glDeleteTextures(1, &glowTexture_);
        glGenTextures(1, &glowTexture_);
        bindTexture(0, glowTexture_);
        glTexImage2D(GL_TEXTURE_2D, 0, hdr ? GL_RGBA16F : GL_RGBA8, w, h, 0, GL_RGBA, hdr ? GL_FLOAT : GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl::GenFramebuffers(1, &glowTarget_);
        gl::BindFramebuffer(GL_FRAMEBUFFER, glowTarget_);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, glowTexture_, 0);
        if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            log::warning("landmark glow is unavailable on this graphics driver");
            gl::DeleteFramebuffers(1, &glowTarget_);
            glowTarget_ = 0;
        }
        gl::BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(target));
    }
    if (!glowTarget_) return;
    // Resolves multisampling too; the effect therefore also works in UI
    // viewports and secondary render targets without changing their storage.
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(target));
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, glowTarget_);
    gl::BlitFramebuffer(viewport[0], viewport[1], viewport[0] + w, viewport[1] + h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gl::BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(target));
    landmarkGlowShader_.use();
    landmarkGlowShader_.set("uScene", 0);
    landmarkGlowShader_.set("uStrength", options.light.darkness * ((monument ? 0.65f : 0.28f) + options.atmosphere.mist * 0.15f));
    landmarkGlowShader_.set("uHighlightRange", monument ? Vec2{0.32f, 0.85f} : Vec2{0.65f, 0.95f});
    bindTexture(0, glowTexture_);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    gl::BindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ++stats.drawCalls;
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void CityRenderer::drawLandmarkEffects(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats) {
    const Atmosphere& a = options.atmosphere;
    if (a.landmarkLight <= 0 || options.light.darkness <= 0.0f || options.underground || options.wireframe) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    glDepthMask(GL_FALSE);
    glEnable(GL_PROGRAM_POINT_SIZE);
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    for (const Batch& b : batches_) {
        if (b.landmark == LandmarkModel::None || !b.visible) continue;
        bindInstances(b);
        if (b.landmark == LandmarkModel::Eiffel && a.sparkle > 0.0f) {
            setCommon(sparkleShader_, viewProjection, camera, options, false);
            sparkleShader_.set("uTime", seconds);
            sparkleShader_.set("uLandmarkTop", b.mesh->boundsMax.y);
            sparkleShader_.set("uPixelHeight", static_cast<float>(viewport[3]));
            sparkleShader_.set("uSparkle", a.sparkle);
            sparkleShader_.set("uDiffuse", 0);
            for (const Part& part : b.parts) {
                // Use each material's own vertex range so a multi-material
                // tower does not draw all its flash points several times.
                bindTexture(0, part.diffuse);
                sparkleShader_.set("uAlphaTest", part.alphaTest ? 1 : 0);
                const auto sub = std::find_if(b.mesh->subMeshes.begin(), b.mesh->subMeshes.end(), [&](const SubMesh& m) { return m.firstIndex == part.first; });
                if (sub == b.mesh->subMeshes.end()) continue;
                gl::DrawArraysInstanced(GL_POINTS, static_cast<GLint>(sub->firstVertex), static_cast<GLsizei>(sub->vertexCount), static_cast<GLsizei>(b.visible));
                ++stats.drawCalls;
            }
        }
        if (a.newYear) {
            setCommon(fireworksShader_, viewProjection, camera, options, false);
            fireworksShader_.set("uTime", seconds);
            const Vec3 extent = b.mesh->boundsMax - b.mesh->boundsMin;
            // Smaller London landmarks need enough launch speed to clear
            // their roofs under the same ballistic gravity as the Eiffel show.
            const float height = b.landmark == LandmarkModel::Eiffel ? b.mesh->boundsMax.y : std::max(90.0f, extent.y);
            fireworksShader_.set("uLandmarkTop", height);
            fireworksShader_.set("uFireworkOrigin", Vec3{b.mesh->center.x, std::max(0.0f, b.mesh->boundsMin.y), b.mesh->center.z});
            fireworksShader_.set("uLaunchRadius", Vec2{std::max(height * 0.36f, extent.x * 0.55f), std::max(height * 0.36f, extent.z * 0.55f)});
            fireworksShader_.set("uPixelHeight", static_cast<float>(viewport[3]));
            gl::DrawArraysInstanced(GL_POINTS, 0, 12 * 96 * 4, static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
        if (b.landmark == LandmarkModel::Eiffel && a.landmarkBeacon) {
            const Vec3 source{b.mesh->center.x, b.mesh->boundsMax.y * 0.902f, b.mesh->center.z};
            setCommon(beaconShader_, viewProjection, camera, options, false);
            beaconShader_.set("uBeaconSource", source);
            beaconShader_.set("uTime", seconds);
            beaconShader_.set("uBeamLength", std::max(600.0f, b.mesh->boundsMax.y * 5.0f));
            beaconShader_.set("uMist", std::clamp(a.mist + a.rain * 0.3f, 0.0f, 1.0f));
            for (int beam = 0; beam < 4; ++beam) {
                beaconShader_.set("uBeamIndex", beam);
                gl::DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(b.visible));
                ++stats.drawCalls;
            }
            const Axes axes = axesOf(camera);
            setCommon(lampHaloShader_, viewProjection, camera, options, false);
            lampHaloShader_.set("uRight", axes.right);
            lampHaloShader_.set("uUp", axes.up);
            lampHaloShader_.set("uLampAnchor", source);
            lampHaloShader_.set("uLampRadius", -1.0f);
            gl::DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
    }
    glDisable(GL_PROGRAM_POINT_SIZE);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void CityRenderer::setLinePaths(const std::vector<LinePath>& paths) {
    paths_.clear();
    std::vector<float> data;
    for (const LinePath& p : paths) {
        if (p.left.size() < 2) continue;
        PathDraw d;
        d.first = static_cast<GLint>(data.size() / 5);
        for (std::size_t i = 0; i < p.left.size(); ++i)
            for (const auto& [at, u] : {std::pair{p.left[i], 0.0f}, std::pair{p.right[i], 1.0f}})
                data.insert(data.end(), {at.x, at.y, at.z, u, p.v[i]});
        d.count = static_cast<GLsizei>(data.size() / 5) - d.first;
        d.color = p.color;
        d.pulse = p.pulse;
        paths_.push_back(d);
    }
    if (data.empty()) return;
    gl::BindBuffer(GL_ARRAY_BUFFER, pathBuffer_);
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * sizeof(float)), data.data(), GL_STREAM_DRAW);
}

void CityRenderer::drawLinePaths(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats) {
    if (paths_.empty()) return;
    setCommon(pathShader_, viewProjection, camera, options, false);
    pathShader_.set("uTimer", seconds);
    pathShader_.set("uTexture", 0);
    gl::ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures_.get("metro/graphics/path.dds").id);
    // A decal (MATERIAL_DECAL): over the way it lies on, seen from both sides.
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-2.0f, -8.0f);
    gl::BindVertexArray(pathVao_);
    for (const PathDraw& d : paths_) {
        const auto channel = [&](int shift) { return static_cast<float>(d.color >> shift & 0xFF) / 255.0f; };
        pathShader_.set("uColor", channel(16), channel(8), channel(0), channel(24));
        pathShader_.set("uPulse", d.pulse);
        glDrawArrays(GL_TRIANGLE_STRIP, d.first, d.count);
        ++stats.drawCalls;
    }
    gl::BindVertexArray(0);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void CityRenderer::drawLampHalos(const Camera& camera, const Mat4& viewProjection, const RenderOptions& options, RenderStats& stats) {
    if (!options.atmosphere.windows || options.light.darkness <= 0.0f || options.underground || options.wireframe) return;
    const Axes axes = axesOf(camera);
    setCommon(lampHaloShader_, viewProjection, camera, options, false);
    lampHaloShader_.set("uRight", axes.right);
    lampHaloShader_.set("uUp", axes.up);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    glDepthMask(GL_FALSE);
    for (const Batch& b : batches_) {
        if (!b.streetLamp || !b.visible) continue;
        bindInstances(b);
        lampHaloShader_.set("uLampRadius", b.lampRadius);
        for (const Vec3& anchor : b.lampAnchors) {
            lampHaloShader_.set("uLampAnchor", anchor);
            gl::DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(b.visible));
            ++stats.drawCalls;
        }
    }
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void CityRenderer::drawSpray(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats) {
    // As the weather mod: from a quarter wet, stronger in a downpour.
    const Atmosphere& a = options.atmosphere;
    const float water = a.wetness * 0.25f + a.puddles * 0.75f;
    const float strength = std::clamp((water - 0.15f) / 0.85f, 0.0f, 1.0f) * (1 + 0.3f * a.heavy);
    if (strength <= 0.01f || sprays_.empty() || !options.agents) return;
    // The nearest cars within 140 m.
    const Vec3 eye = camera.eye();
    std::vector<std::pair<float, std::size_t>> nearby;
    for (std::size_t i = 0; i < sprays_.size(); ++i) {
        const auto& s = sprays_[i];
        const float dx = s[0] - eye.x, dy = s[1] - eye.y, dz = s[2] - eye.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < 140.0f * 140.0f) nearby.push_back({d2, i});
    }
    if (nearby.empty()) return;
    const std::size_t count = std::min<std::size_t>(kSprayEmitters, nearby.size());
    std::partial_sort(nearby.begin(), nearby.begin() + static_cast<std::ptrdiff_t>(count), nearby.end());
    std::array<float, kSprayEmitters * 4> emitter{}, motion{}, wheels{};
    for (std::size_t k = 0; k < count; ++k) {
        const auto& s = sprays_[nearby[k].second];
        // A crawl creates little spray; a faster car gradually develops a fan.
        const float fast = std::clamp((s[4] - 3.0f) / 14.0f, 0.0f, 1.0f);
        std::copy_n(s.begin(), 4, emitter.begin() + static_cast<std::ptrdiff_t>(k * 4));
        motion[k * 4] = s[4];
        motion[k * 4 + 1] = s[5];
        motion[k * 4 + 2] = std::min(1.0f, strength * (fast * fast * (3.0f - 2.0f * fast)));
        motion[k * 4 + 3] = s[7];
        wheels[k * 4] = s[6];
        wheels[k * 4 + 1] = s[8];
    }
    const Axes axes = axesOf(camera);
    setCommon(sprayShader_, viewProjection, camera, options, false);
    sprayShader_.setArray("uEmitter", emitter.data(), static_cast<int>(count));
    sprayShader_.setArray("uMotion", motion.data(), static_cast<int>(count));
    sprayShader_.setArray("uWheel", wheels.data(), static_cast<int>(count));
    sprayShader_.set("uTime", seconds);
    sprayShader_.set("uRight", axes.right);
    sprayShader_.set("uUp", axes.up);
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    sprayShader_.set("uPixelScale", 2.0f * std::tan(camera.fovY * 0.5f) / static_cast<float>(std::max(1, viewport[3])));
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    gl::BindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(count * kSprayDrops * 6));
    ++stats.drawCalls;
    gl::BindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void CityRenderer::drawPrecipitation(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats) {
    const Atmosphere& a = options.atmosphere;
    const Axes axes = axesOf(camera);
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    const float pixelScale = 2.0f * std::tan(camera.fovY * 0.5f) / static_cast<float>(std::max(1, viewport[3]));
    const Vec3 wind = Vec3{1.5f, 0, -1.0f} * (a.wind * 1.2f);
    // A near curtain retains fine drops; a second volume carries the shower
    // across the city. Snow keeps its own slower, single volume.
    for (int layer = 0; layer < 3; ++layer) {
        const bool snow = layer == 2;
        const float amount = snow ? a.snow : a.rain;
        if (amount <= 0.01f) continue;
        const float box = snow ? std::clamp(camera.distance * 1.1f, 40.0f, 420.0f) :
                          layer == 0 ? 65.0f : std::clamp(camera.distance * 0.95f, 110.0f, 1100.0f);
        const Vec3 centre = snow ? camera.eye() + axes.forward * (camera.distance * 0.55f) :
                            layer == 0 ? camera.eye() + axes.forward * 30.0f :
                            camera.eye() + axes.forward * (camera.distance * 0.65f);
        const float nearShare = 0.50f * std::clamp((300.0f - camera.distance) / 210.0f, 0.0f, 1.0f);
        // Normal rain about a third as dense as a downpour (OpenCiM's).
        const float density = snow ? std::sqrt(amount) : std::pow(amount, 1.4f) * (layer == 0 ? std::max(nearShare, 0.25f) : 1.0f);
        const int drops = static_cast<int>(static_cast<float>(kFallDrops) * std::min(1.0f, density));
        setCommon(fallShader_, viewProjection, camera, options, false);
        fallShader_.set("uBoxOrigin", centre - Vec3{box, box, box} * 0.5f);
        fallShader_.set("uBox", box);
        // Physical speed and size stay independent of zoom. Storm wind bends
        // the streaks more strongly, with slow continuous gusts.
        const float gustOffset = -0.22f / 0.73f * std::cos(seconds * 0.73f) - 0.12f / 1.31f * std::cos(seconds * 1.31f);
        const Vec3 velocity = snow ? Vec3{0, -1.1f, 0} + wind * 0.6f :
                              Vec3{0, -17.0f - amount * 7.0f, 0} + wind * 1.4f;
        fallShader_.set("uVelocity", velocity);
        fallShader_.set("uGustOffset", wind * (1.4f * gustOffset));
        fallShader_.set("uPixelScale", pixelScale);
        fallShader_.set("uTime", seconds + (layer == 1 ? 137.0f : 0.0f));
        // A drop falls 6 to 9 m/s: 0.25 to 0.6 m in a 1/30 s exposure.
        fallShader_.set("uSize", snow ? Vec2{0, 0.025f} : Vec2{0.25f + amount * 0.35f, 0.004f});
        fallShader_.set("uSnow", snow ? 1 : 0);
        fallShader_.set("uRight", axes.right);
        fallShader_.set("uUp", axes.up);
        fallShader_.set("uOpacity", snow ? 0.9f : (layer == 0 ? 0.40f : 0.55f) * (0.45f + 0.55f * amount));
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

void CityRenderer::setParticles(const std::vector<Particle>& particles, const std::vector<ParticleField::Flat>& emitters) {
    for (ParticleGroup& g : particleGroups_) g.particles.clear();
    // One group a picture and blending, kept from frame to frame.
    std::vector<int> groupOf(emitters.size(), -1);
    for (std::size_t e = 0; e < emitters.size(); ++e) {
        const EmitterDef& d = *emitters[e].def;
        const auto it = std::find_if(particleGroups_.begin(), particleGroups_.end(),
            [&](const ParticleGroup& g) { return g.texture == d.texture && g.additive == d.additive; });
        if (it != particleGroups_.end()) groupOf[e] = static_cast<int>(it - particleGroups_.begin());
        else {
            groupOf[e] = static_cast<int>(particleGroups_.size());
            particleGroups_.push_back({d.texture, d.additive, {}});
        }
    }
    for (const Particle& p : particles) {
        if (p.emitter >= groupOf.size()) continue;
        const auto channel = [&](int shift) { return static_cast<float>((p.color >> shift) & 0xFF) / 255.0f; };
        particleGroups_[static_cast<std::size_t>(groupOf[p.emitter])].particles.push_back(
            {p.position.x, p.position.y, p.position.z, p.size, channel(16), channel(8), channel(0), channel(24), p.orient});
    }
}

void CityRenderer::drawParticles(const Camera& camera, const Mat4& viewProjection, const RenderOptions& options, RenderStats& stats) {
    std::size_t total = 0;
    for (const ParticleGroup& g : particleGroups_) total += g.particles.size();
    if (!total || options.wireframe) return;
    if (!particleVao_) {
        const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
        gl::GenVertexArrays(1, &particleVao_);
        gl::BindVertexArray(particleVao_);
        GLuint corners = 0;
        gl::GenBuffers(1, &corners);
        gl::BindBuffer(GL_ARRAY_BUFFER, corners);
        gl::BufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
        gl::EnableVertexAttribArray(0);
        gl::VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        gl::GenBuffers(1, &particleBuffer_);
        gl::BindBuffer(GL_ARRAY_BUFFER, particleBuffer_);
        constexpr GLsizei stride = 9 * sizeof(float);
        gl::EnableVertexAttribArray(1);
        gl::VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, nullptr);
        gl::VertexAttribDivisor(1, 1);
        gl::EnableVertexAttribArray(2);
        gl::VertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, bufferOffset(4 * sizeof(float)));
        gl::VertexAttribDivisor(2, 1);
        gl::EnableVertexAttribArray(3);
        gl::VertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, stride, bufferOffset(8 * sizeof(float)));
        gl::VertexAttribDivisor(3, 1);
        gl::BindVertexArray(0);
    }
    // Blended ones from the farthest (sortParticles), then the added ones,
    // whose order does not matter.
    const Vec3 eye = camera.eye();
    std::vector<std::array<float, 9>> all;
    all.reserve(total);
    struct Draw { const ParticleGroup* group; GLint first; GLsizei count; };
    std::vector<Draw> draws;
    for (const bool additive : {false, true})
        for (ParticleGroup& g : particleGroups_) {
            if (g.additive != additive || g.particles.empty()) continue;
            if (!additive)
                std::sort(g.particles.begin(), g.particles.end(), [&](const auto& a, const auto& b) {
                    const float da = (a[0] - eye.x) * (a[0] - eye.x) + (a[1] - eye.y) * (a[1] - eye.y) + (a[2] - eye.z) * (a[2] - eye.z);
                    const float db = (b[0] - eye.x) * (b[0] - eye.x) + (b[1] - eye.y) * (b[1] - eye.y) + (b[2] - eye.z) * (b[2] - eye.z);
                    return da > db;
                });
            draws.push_back({&g, static_cast<GLint>(all.size()), static_cast<GLsizei>(g.particles.size())});
            all.insert(all.end(), g.particles.begin(), g.particles.end());
        }
    gl::BindBuffer(GL_ARRAY_BUFFER, particleBuffer_);
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(all.size() * sizeof(all[0])), all.data(), GL_STREAM_DRAW);
    const Axes axes = axesOf(camera);
    setCommon(particleShader_, viewProjection, camera, options, false);
    particleShader_.set("uRight", axes.right);
    particleShader_.set("uUp", axes.up);
    particleShader_.set("uTexture", 0);
    particleShader_.set("uGlow", options.atmosphere.windows ? 1 : 0);
    gl::ActiveTexture(GL_TEXTURE0);
    glEnable(GL_BLEND);
    glDepthMask(GL_FALSE);
    gl::BindVertexArray(particleVao_);
    for (const Draw& d : draws) {
        glBindTexture(GL_TEXTURE_2D, d.group->texture.empty() ? textures_.white().id : textures_.get(d.group->texture).id);
        particleShader_.set("uAdditive", d.group->additive ? 1 : 0);
        glBlendFunc(GL_SRC_ALPHA, d.group->additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
        // The instance attributes start at the group's first particle.
        gl::BindBuffer(GL_ARRAY_BUFFER, particleBuffer_);
        constexpr GLsizei stride = 9 * sizeof(float);
        const std::size_t base = static_cast<std::size_t>(d.first) * stride;
        gl::VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, bufferOffset(base));
        gl::VertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, bufferOffset(base + 4 * sizeof(float)));
        gl::VertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, stride, bufferOffset(base + 8 * sizeof(float)));
        gl::DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, d.count);
        ++stats.drawCalls;
        stats.instances += static_cast<std::size_t>(d.count);
    }
    gl::BindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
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
    bindTexture(kShadowUnit, noShadows_);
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
    const auto boats = options.waterDisturbances ? std::span<const WaterSurface::Boat>(boatWakes_) : std::span<const WaterSurface::Boat>{};
    if (options.water && hasWater_ && waterStateTexture_ && waterSurface_.advance(seconds, boats, options.atmosphere.wind)) {
        bindTexture(6, waterStateTexture_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, waterSurface_.width(), waterSurface_.depth(), GL_RGBA, GL_FLOAT, waterSurface_.pixels().data());
    }
    // Whoever drew before may have left these on: the interface blends.
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    for (Batch& batch : batches_) {
        if (!batch.ride || batch.ride->animation.duration <= 0) continue;
        auto& ride = *batch.ride;
        const float time = std::fmod(std::max(seconds, 0.0f) * ride.speed, ride.animation.duration);
        const auto vertices = skinVertices(ride.mesh, ride.restMatrices,
                                          ride.skeleton.worldMatrices(ride.animation.sample(ride.skeleton, time)));
        gl::BindBuffer(GL_ARRAY_BUFFER, ride.gpu->vertices);
        gl::BufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)), vertices.data());
    }
    // Underground the sun does not reach: no shadows (assumed).
    const GLuint shadowMap = options.underground ? 0 : updateShadows(camera, options, stats, seconds);
    const bool wetGround = !options.underground && (options.atmosphere.wetness > 0.001f || options.atmosphere.puddles > 0.001f);
    if (wetGround && !chunks_.empty()) updateSurfaceMap(camera, stats);
    if (options.underground && !chunks_.empty()) updateDug();

    const int w = std::max(1, static_cast<int>(std::lround(static_cast<float>(width) * options.scale)));
    const int h = std::max(1, static_cast<int>(std::lround(static_cast<float>(height) * options.scale)));
    resizeTarget(w, h, options.samples, options.hdr);
    reflectionActive_ = false;
    if (options.water && options.waterReflections && hasWater_ && !options.underground && !chunks_.empty()) {
        const int rw = std::max(1, w / 2), rh = std::max(1, h / 2);
        if (rw != reflectionWidth_ || rh != reflectionHeight_) {
            if (reflectionTarget_) gl::DeleteFramebuffers(1, &reflectionTarget_);
            if (reflectionTexture_) glDeleteTextures(1, &reflectionTexture_);
            if (reflectionDepth_) gl::DeleteRenderbuffers(1, &reflectionDepth_);
            reflectionWidth_ = rw; reflectionHeight_ = rh;
            glGenTextures(1, &reflectionTexture_);
            glBindTexture(GL_TEXTURE_2D, reflectionTexture_);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rw, rh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl::GenRenderbuffers(1, &reflectionDepth_);
            gl::BindRenderbuffer(GL_RENDERBUFFER, reflectionDepth_);
            gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_DEPTH_COMPONENT24, rw, rh);
            gl::GenFramebuffers(1, &reflectionTarget_);
            gl::BindFramebuffer(GL_FRAMEBUFFER, reflectionTarget_);
            gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, reflectionTexture_, 0);
            gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, reflectionDepth_);
            if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                log::warning("water reflections are unavailable on this graphics driver");
                gl::DeleteFramebuffers(1, &reflectionTarget_);
                reflectionTarget_ = 0;
            }
        }
        if (reflectionTarget_) {
            Camera reflected = camera;
            const float level = static_cast<float>(GridMap::kWaterLevel) * GridMap::kHeightUnit;
            reflected.target.y = 2 * level - camera.target.y;
            reflected.pitch = -camera.pitch;
            reflectionProjection_ = reflected.viewProjection(static_cast<float>(width) / static_cast<float>(height));
            RenderOptions reflectedOptions = options;
            reflectedOptions.water = false;
            // Terrain below the water plane would hide the reflected quays and
            // buildings from the mirrored camera.
            reflectedOptions.terrain = false;
            reflectedOptions.atmosphere.sky = false;
            reflectedOptions.atmosphere.rain = reflectedOptions.atmosphere.snow = 0;
            gl::BindFramebuffer(GL_FRAMEBUFFER, reflectionTarget_);
            glViewport(0, 0, rw, rh);
            drawScene(reflected, static_cast<float>(width) / static_cast<float>(height), seconds, reflectedOptions, shadowMap, stats);
            reflectionActive_ = true;
        }
    }
    gl::BindFramebuffer(GL_FRAMEBUFFER, target_);
    if (target_) glViewport(0, 0, w, h);
    else glViewport(0, 0, width, height);
    lastShadows_ = shadowMap;
    drawScene(camera, static_cast<float>(width) / static_cast<float>(height), seconds, options, shadowMap, stats);
    reflectionActive_ = false;

    if (target_) {
        if (resolved_) {
            gl::BindFramebuffer(GL_READ_FRAMEBUFFER, target_);
            gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved_);
            gl::BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        if (sceneTexture_) {
            if (!bloom_) bloom_ = std::make_unique<Bloom>();
            if (bloom_->apply(sceneTexture_, w, h, 0, width, height, options.bloom)) {
                gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
                glViewport(0, 0, width, height);
                return stats;
            }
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
