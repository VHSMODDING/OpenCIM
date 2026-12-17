// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/ObjectMesh.h"
#include "game/City.h"
#include "game/Lighting.h"
#include "game/WalkCycle.h"
#include "render/Camera.h"
#include "render/Shader.h"
#include "render/TextureCache.h"
#include "sim/Agent.h"

#include <array>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ocim {

struct RenderOptions {
    bool terrain = true, water = true, objects = true, agents = true, wireframe = false;
    bool shadows = true, surfaceDetail = true; ///< the latter: normal and specular maps
    float fogStart = 300.0f, fogLength = 1500.0f; ///< values from the game's engine.script
    Lighting light;
    float detail = 1.0f; ///< larger values keep small objects visible further away
};

struct RenderStats {
    std::size_t drawCalls = 0, instances = 0, triangles = 0;
};

/// Draws a City, or a single mesh for the asset explorer. Only reads the
/// simulation side, never changes it.
class CityRenderer {
public:
    static constexpr int kGroundTextureCount = 14;

    CityRenderer(const Vfs& vfs, TextureCache& textures);
    ~CityRenderer();
    CityRenderer(const CityRenderer&) = delete;
    CityRenderer& operator=(const CityRenderer&) = delete;

    void setCity(const City& city);
    /// A model that agents refer to by index; `walk` is set for people.
    struct AgentKind {
        const ObjectDef* def = nullptr;
        const WalkCycle* walk = nullptr;
    };
    /// Call after setCity(). What the kinds point to is only read here.
    void setAgentKinds(const std::vector<AgentKind>& kinds);
    void setAgents(const std::vector<Agent>& agents);
    /// Stops drawing an object of the map, by its index in GridMap::items.
    void hideItem(std::uint32_t item);
    /// Shows one .object file alone. Returns its radius in metres.
    float setSingleObject(const std::string& meshPath);
    void clear();

    RenderStats draw(const Camera& camera, int width, int height, float seconds, const RenderOptions& options);

private:
    struct Instance { float x, y, z, yaw, scaleX, scaleZ, pitch, red, green, blue; };
    struct Part {
        GLsizei count = 0;
        std::uint32_t first = 0;
        GLuint diffuse = 0, occlusion = 0;
        GLuint normal = 0, specular = 0, illumination = 0; ///< 0: none
        enum class Pass { Opaque, Decal, Blend, Additive } pass = Pass::Opaque;
        bool alphaTest = false, tinted = false, swapUv = false;
        float opacity = 1;
        Vec3 color{1, 1, 1};
    };
    struct GpuMesh {
        GLuint vao = 0, vertices = 0, indices = 0;
        std::vector<SubMesh> subMeshes;
        Vec3 center;
        float radius = 0;
        std::size_t triangles = 0;
        bool hasUv2 = false;
    };
    std::unordered_map<std::uint32_t, std::pair<std::size_t, std::size_t>> itemInstance_; ///< item: batch, instance
    struct Batch {
        const GpuMesh* mesh = nullptr;
        std::vector<Part> parts;
        std::vector<Instance> instances;
        std::size_t firstVisible = 0, visible = 0;
        bool agents = false;
    };

    const GpuMesh* loadMesh(const std::string& path);
    void upload(GpuMesh& target, const ObjectMesh& object, const std::vector<Vertex>& vertices);
    std::vector<Part> loadParts(const GpuMesh& mesh, const std::string& meshPath, const ObjectDef* def, unsigned variation);
    void drawTerrain(const Camera& camera, const Frustum& frustum, RenderStats& stats);
    void drawWater(float seconds, RenderStats& stats);
    /// Collects what the frustum sees and is at least `minimumSize` times its distance to
    /// `eye` (or that large in metres when there is no eye).
    void cullObjects(const Vec3* eye, const Frustum& frustum, float minimumSize, const RenderOptions& options, RenderStats& stats);
    void bindInstances(const Batch& batch) const;
    Mat4 drawShadows(const Camera& camera, const RenderOptions& options, RenderStats& stats);
    void drawObjects(bool translucent, const RenderOptions& options, RenderStats& stats);
    void setCommon(const Shader& shader, const Mat4& viewProjection, const Camera& camera, const RenderOptions& options, const Mat4& shadow) const;

    const Vfs& vfs_;
    TextureCache& textures_;
    Shader objectShader_, terrainShader_, waterShader_, shadowShader_;
    GLuint shadowMap_ = 0, shadowTarget_ = 0;

    std::unordered_map<std::string, GpuMesh> meshes_;
    std::vector<Batch> batches_;
    std::vector<std::size_t> agentBatch_; ///< first batch of each agent kind
    std::vector<Instance> visible_;
    GLuint instanceBuffer_ = 0;

    struct TerrainLod { GLsizei offset = 0, count = 0; };
    struct Chunk { Vec3 center; float radius = 0; std::uint32_t x = 0, z = 0; };
    GLuint terrainVao_ = 0, terrainVertices_ = 0, terrainIndices_ = 0;
    std::array<TerrainLod, 3> terrainLods_;
    std::vector<Chunk> chunks_;
    GLuint heightTexture_ = 0, attributeTexture_ = 0; ///< owned
    std::array<GLuint, kGroundTextureCount> groundTextures_{};   ///< owned by the texture cache
    GLuint waterTexture_ = 0;                                    ///< idem
    std::uint32_t mapWidth_ = 0, mapDepth_ = 0;
    float cellSize_ = 3.0f;
};

} // namespace ocim
