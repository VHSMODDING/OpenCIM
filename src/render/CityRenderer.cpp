// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/CityRenderer.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"

#include <cstddef>
#include <iterator>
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
uniform vec3 uFogColor;
uniform vec3 uToSun;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform float uDarkness;
uniform mat4 uShadowMatrix;
uniform sampler2DShadow uShadowMap;
uniform bool uShadows;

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
vec3 applyFog(vec3 color, vec3 position) {
    return mix(color, uFogColor, clamp((distance(position, uEye) - uFog.x) / uFog.y, 0.0, 1.0));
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
out vec3 vPosition;
out vec3 vNormal;
out vec2 vUv;
out vec2 vUv2;
flat out vec3 vTint;
flat out vec4 vOverlay;
void main() {
    vTint = iTint;
    vOverlay = iOverlay;
    float c = cos(iPositionYaw.w), s = sin(iPositionYaw.w);
    float cp = cos(iScalePitch.z), sp = sin(iScalePitch.z);
    mat3 turn = mat3(c, 0.0, -s, 0.0, 1.0, 0.0, s, 0.0, c) * mat3(1.0, 0.0, 0.0, 0.0, cp, sp, 0.0, -sp, cp);
    vPosition = turn * (aPosition * vec3(iScalePitch.x, 1.0, iScalePitch.y)) + iPositionYaw.xyz;
    vNormal = turn * aNormal;
    vUv = aUv;
    vUv2 = aUv2;
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";

constexpr const char* kObjectFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
in vec2 vUv;
in vec2 vUv2;
flat in vec3 vTint;
flat in vec4 vOverlay;
out vec4 oColor;
uniform sampler2D uDiffuse;
uniform sampler2D uOcclusion;
uniform sampler2D uNormal;
uniform sampler2D uSpecular;
uniform sampler2D uIllumination;
uniform int uMaps; // 1: normal, 2: specular, 4: illumination
uniform bool uGlow;
uniform bool uAlphaTest;
uniform bool uTinted;
uniform bool uSwapUv;
uniform float uOpacity;
uniform vec3 uColor;
void main() {
    vec4 color = texture(uDiffuse, uSwapUv ? vUv2 : vUv) * vec4(uColor, 1.0);
    if (uAlphaTest && color.a < 0.5) discard;
    bool marked = vTint.r > 2.0;
    if (uTinted) color.rgb *= mix(vec3(1.0), marked ? vTint - vec3(4.0, 0.0, 0.0) : vTint, color.a);
    vec2 uv = uSwapUv ? vUv2 : vUv;
    vec3 flatNormal = normalize(gl_FrontFacing ? vNormal : -vNormal);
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
        lit = shade(color.rgb, normal, texture(uOcclusion, uSwapUv ? vUv : vUv2).r, sun);
        if ((uMaps & 2) != 0) {
            vec3 halfway = normalize(uToSun + normalize(uEye - vPosition));
            lit += texture(uSpecular, uv).rgb * uSunColor * (pow(max(dot(normal, halfway), 0.0), 40.0) * sun * 0.6);
        }
        if ((uMaps & 4) != 0) lit += texture(uIllumination, uv).rgb * uDarkness;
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
void main() {
    if (uAlphaTest && texture(uDiffuse, uSwapUv ? vUv2 : vUv).a < 0.5) discard;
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
float heightAt(ivec2 c) {
    return float(texelFetch(uHeight, clamp(c, ivec2(0), textureSize(uHeight, 0) - 1), 0).r) * (3.0 / 256.0);
}
void main() {
    ivec2 c = min(ivec2(uChunk + aCell), textureSize(uHeight, 0));
    vPosition = vec3(float(c.x) * uCellSize, heightAt(c) - uDrop, float(c.y) * uCellSize);
    vNormal = vec3(heightAt(c - ivec2(1, 0)) - heightAt(c + ivec2(1, 0)), 2.0 * uCellSize,
                   heightAt(c - ivec2(0, 1)) - heightAt(c + ivec2(0, 1)));
    gl_Position = uViewProjection * vec4(vPosition, 1.0);
}
)";

constexpr const char* kTerrainFragment = R"(
in vec3 vPosition;
in vec3 vNormal;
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
    if ((attributes & 0x28u) == 0u && !covered)
        color = mix(color, texture(uGround[3], uv).rgb, smoothstep(0.75, 0.55, normal.y));
    oColor = vec4(applyFog(shade(color, normal, 1.0, sunlight(vPosition, normal)), vPosition), 1.0);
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
/// Where the original engine goes over to its lighter meshes and stops drawing
/// GRID_ITEM_HIDE_LOD items (GSystem.dll, FUN_100d6ab0 and FUN_100eb5a0).
constexpr float kLightDistance = 300;
/// Extra width of the shadow map, so that it stays good while the camera
/// moves: $shadows.safeMargin in the game's engine.script.
constexpr float kShadowMargin = 1.4f;

const void* bufferOffset(std::size_t n) { return reinterpret_cast<const void*>(n); }

} // namespace

CityRenderer::CityRenderer(const Vfs& vfs, TextureCache& textures)
    : vfs_(vfs), textures_(textures), objectShader_(kCommon, kObjectVertex, kObjectFragment),
      terrainShader_(kCommon, kTerrainVertex, kTerrainFragment), waterShader_(kCommon, kWaterVertex, kWaterFragment), shadowShader_(kCommon, kObjectVertex, kShadowFragment),
      earthShader_(kCommon, kEarthVertex, kEarthFragment) {
    gl::GenBuffers(1, &instanceBuffer_);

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
    for (const GLuint index : {4u, 5u, 6u, 7u}) {
        gl::EnableVertexAttribArray(index);
        gl::VertexAttribDivisor(index, 1);
    }
    gl::BindVertexArray(0);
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
        part.tinted = (tint || (def && !def->colorMap.empty())) && m.alpha != Material::Alpha::None;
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
        batches_[kept[before]].lightBatch = batches_.size();
        batches_.push_back(std::move(b));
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
    if (const auto it = itemInstance_.find(item); it != itemInstance_.end() && it->second.first < batches_.size())
        batches_[it->second.first].instances[it->second.second].y = -1e6f;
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
            b.reach = std::hypot(static_cast<float>(kind.def->width), static_cast<float>(kind.def->length)) * cellSize_ / 2;
            if (kind.walk) {
                GpuMesh& g = meshes_[path + "#" + std::to_string(frame)];
                if (!g.vao) upload(g, kind.walk->mesh, kind.walk->mesh.mesh, kind.walk->frames[frame]);
                b.mesh = &g;
                b.parts = frame ? batches_.back().parts : loadParts(g, path, kind.def, 0);
            } else {
                b.mesh = loadMesh(path);
                if (b.mesh) b.parts = loadParts(*b.mesh, path, kind.def, 0);
            }
            batches_.push_back(std::move(b)); // kept without a mesh, agents count on the position
        }
    }
}

void CityRenderer::setAgents(const std::vector<Agent>& agents) {
    for (Batch& b : batches_)
        if (b.agents) b.instances.clear();
    for (const Agent& a : agents) {
        if (a.kind >= agentBatch_.size()) continue;
        const std::size_t i = agentBatch_[a.kind] + a.frame;
        if (i < batches_.size() && batches_[i].mesh)
            batches_[i].instances.push_back({a.position.x, a.position.y, a.position.z, a.yaw, 1, 1, a.pitch, a.tint.x + (a.marked ? kMark : 0), a.tint.y, a.tint.z});
    }
}

float CityRenderer::setSingleObject(const std::string& meshPath) {
    clear();
    const GpuMesh* mesh = loadMesh(meshPath);
    if (!mesh) return 0;
    Batch b;
    b.mesh = mesh;
    b.parts = loadParts(*mesh, meshPath, nullptr, 0);
    b.instances.push_back({-mesh->center.x, -mesh->center.y, -mesh->center.z, 0, 1, 1, 0, 1, 1, 1});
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

void CityRenderer::setCommon(const Shader& shader, const Mat4& viewProjection, const Camera& camera, const RenderOptions& options, bool shadows) const {
    shader.use();
    shader.set("uViewProjection", viewProjection);
    shader.set("uEye", camera.eye());
    shader.set("uFog", Vec2{options.fogStart, options.fogLength});
    shader.set("uFogColor", options.light.fogColor);
    shader.set("uToSun", options.light.toSun);
    shader.set("uSunColor", options.light.sunColor);
    shader.set("uAmbient", options.light.ambient);
    shader.set("uDarkness", options.light.darkness);
    shader.set("uShadowMatrix", shadowMatrix_);
    shader.set("uShadowMap", kShadowUnit);
    shader.set("uShadows", shadows ? 1 : 0);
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
            const float smallest = b.agents ? view.minimumAgent : view.minimumSize;
            std::vector<Instance>* light = b.lightBatch ? &batches_[b.lightBatch].instances : nullptr;
            if (view.underground && !b.agents && !b.tunnel) continue;
            for (const Instance& i : b.instances) {
                // Underground, of what moves: tunnel pieces and what is clearly below the ground.
                if (view.underground && b.agents && !b.tunnel && i.y > surface(i.x, i.z) - 2) continue;
                const float scale = std::max(1.0f, std::max(i.scaleX, i.scaleZ));
                const float c = std::cos(i.yaw), s = std::sin(i.yaw);
                const Vec3 local = b.mesh->center;
                const Vec3 center{i.x + local.x * c + local.z * s, i.y + local.y, i.z - local.x * s + local.z * c};
                const float radius = b.mesh->radius * scale;
                const Vec3 d = view.eye ? center - *view.eye : Vec3{1, 0, 0};
                const float squared = dot(d, d);
                if (radius * radius < smallest * smallest * squared || !view.frustum.sphereVisible(center, radius)) continue;
                const bool far = (light || b.hiddenFar) && squared >= view.lightDistance * view.lightDistance;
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
}

bool CityRenderer::shadowsUsable(const Camera& camera, float needed, const RenderOptions& options) const {
    if (!shadowsValid_ || shadowsObjects_ != options.objects) return false;
    if (shadowsLight_ && !options.lightModels) return false;
    if (dot(shadowSun_, options.light.toSun) < 0.99996f) return false; // half a degree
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
    for (const Batch& b : batches_) {
        if (!b.visible) continue;
        bindInstances(b);
        for (const Part& part : b.parts) {
            if (part.pass != Part::Pass::Opaque) continue;
            if (part.alphaTest) bindTexture(0, part.diffuse);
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
    view.minimumAgent = std::max(view.minimumSize, camera.distance * 0.003f);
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
    for (const Batch& b : batches_) {
        const auto inPass = [&](const Part& p) {
            if (p.pass == Pass::Additive && options.light.darkness <= 0) return false; // lamps are off
            return (p.pass != Pass::Opaque) == translucent;
        };
        if (!b.visible || std::none_of(b.parts.begin(), b.parts.end(), inPass)) continue;
        bindInstances(b);
        for (const Part& part : b.parts) {
            if (!inPass(part)) continue;
            if (translucent) {
                glBlendFunc(GL_SRC_ALPHA, part.pass == Pass::Additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
                if (part.pass == Pass::Decal) {
                    glEnable(GL_POLYGON_OFFSET_FILL);
                    glPolygonOffset(-2, -2);
                } else {
                    glDisable(GL_POLYGON_OFFSET_FILL);
                }
            }
            bindTexture(0, part.diffuse);
            bindTexture(1, part.occlusion);
            int maps = 0;
            if (options.surfaceDetail && part.normal) maps |= 1, bindTexture(2, part.normal);
            if (options.surfaceDetail && part.specular) maps |= 2, bindTexture(3, part.specular);
            if (part.illumination && options.light.darkness > 0) maps |= 4, bindTexture(4, part.illumination);
            objectShader_.set("uMaps", maps);
            objectShader_.set("uGlow", part.pass == Pass::Additive ? 1 : 0);
            objectShader_.set("uAlphaTest", part.alphaTest ? 1 : 0);
            objectShader_.set("uSwapUv", part.swapUv ? 1 : 0);
            objectShader_.set("uOpacity", part.opacity);
            objectShader_.set("uColor", part.color);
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
    const bool shadow = shadowMap != 0;
    const Vec3 sky = options.light.fogColor;
    glClearColor(sky.x, sky.y, sky.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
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
        const Vec3 eye = camera.eye();
        View view{frustum};
        view.eye = &eye;
        view.minimumSize = view.minimumAgent = 0.004f / options.detail; // a few pixels
        view.objects = options.objects;
        view.agents = options.agents;
        if (options.lightModels && !chunks_.empty()) view.lightDistance = kLightDistance;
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
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    gl::BindVertexArray(0);
    gl::ActiveTexture(GL_TEXTURE0);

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
