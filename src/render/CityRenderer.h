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
    bool surfaceDetail = true; ///< normal and specular maps
    int shadowSize = 4096;     ///< side of the shadow map in texels, 0: no shadows
    int samples = 4;           ///< antialiasing, 0: none
    float scale = 1;           ///< resolution of the picture, as a share of the window's
    /// Beyond 300 m: the lighter mesh that many models have, and none of the
    /// small items marked GRID_ITEM_HIDE_LOD. As the original engine does.
    bool lightModels = true;
    float fogStart = 300.0f, fogLength = 1500.0f; ///< values from the game's engine.script
    Lighting light;
    float detail = 1.0f; ///< larger values keep small objects visible further away
    /// GRID_VIEW_UNDERGROUND: only the GRID_ITEM_TUNNEL objects and what moves
    /// below the ground, in earth dug out around them.
    bool underground = false;
};

struct RenderStats {
    std::size_t drawCalls = 0, instances = 0, triangles = 0;
    bool shadowsRedrawn = false; ///< those of the map, usually kept from earlier frames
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
    /// The ground changed in these cells: first x and z, then those after the last.
    void updateGround(const City& city, const std::array<std::uint32_t, 4>& cells);
    /// Stops drawing an object of the map, by its index in GridMap::items.
    void hideItem(std::uint32_t item);
    /// Objects of the map shown in red, by their index in GridMap::items; the others no longer are.
    void markItems(const std::vector<std::uint32_t>& items);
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
    static constexpr float kMark = 4; ///< added to the tint of what is shown in red
    std::vector<std::uint32_t> marked_;
    std::unordered_map<std::uint32_t, std::pair<std::size_t, std::size_t>> itemInstance_; ///< item: batch, instance
    struct Batch {
        const GpuMesh* mesh = nullptr;
        std::vector<Part> parts;
        std::vector<Instance> instances;
        std::size_t firstVisible = 0, visible = 0;
        bool agents = false;
        bool hiddenFar = false;      ///< see RenderOptions::lightModels
        bool light = false;          ///< lighter version: its instances are chosen by cull() each time
        std::size_t lightBatch = 0;  ///< where the lighter version is, 0: none (always after its model)
        bool tunnel = false;         ///< GRID_ITEM_TUNNEL: what the underground view shows
        float reach = 0;             ///< half the footprint's diagonal, in metres
    };
    /// What cull() keeps.
    struct View {
        Frustum frustum;
        const Vec3* eye = nullptr;
        /// Smallest radius, as a share of the distance to `eye`, or in metres without one.
        float minimumSize = 0;
        float minimumAgent = 0;
        bool objects = true, agents = true;
        float lightDistance = 1e9f; ///< lighter models from there on; 0 for all
        bool underground = false;
    };
    struct ShadowMap { GLuint texture = 0, target = 0; };

    const GpuMesh* loadMesh(const std::string& path);
    /// `mesh`: the main or the lighter one of `object`; `vertices`: its own, or a pose.
    void upload(GpuMesh& target, const ObjectMesh& object, const Mesh& mesh, const std::vector<Vertex>& vertices);
    std::vector<Part> loadParts(const GpuMesh& mesh, const std::string& meshPath, const ObjectDef* def, unsigned variation);
    void drawTerrain(const Camera& camera, const Frustum& frustum, RenderStats& stats);
    void drawWater(float seconds, bool underground, RenderStats& stats);
    /// Blocks dug out for the underground view, from the tunnels there are now.
    void updateDug();
    void drawEarth(RenderStats& stats);
    float surface(float x, float z) const; ///< height of the ground at a cell corner near there
    void cull(const View& view, RenderStats& stats);
    void bindInstances(const Batch& batch) const;
    /// Brings the shadows up to date and gives the map to read, 0 for none.
    GLuint updateShadows(const Camera& camera, const RenderOptions& options, RenderStats& stats);
    bool shadowsUsable(const Camera& camera, float needed, const RenderOptions& options) const;
    void drawCasters(RenderStats& stats);
    void resizeShadows(int size);
    void resizeTarget(int width, int height, int samples);
    void deleteTarget();
    void drawObjects(bool translucent, const RenderOptions& options, RenderStats& stats);
    void setCommon(const Shader& shader, const Mat4& viewProjection, const Camera& camera, const RenderOptions& options, bool shadows) const;

    const Vfs& vfs_;
    TextureCache& textures_;
    Shader objectShader_, terrainShader_, waterShader_, shadowShader_, earthShader_;

    // The shadows of the map are drawn once into mapShadows_ and kept while the
    // camera stays inside. Those of what moves go over a copy of them.
    ShadowMap mapShadows_, liveShadows_;
    int shadowSize_ = 0;       ///< as asked; the maps are 0 when they could not be made
    bool shadowsValid_ = false, shadowsLight_ = false, shadowsWhole_ = false, shadowsObjects_ = true;
    float shadowReach_ = 0;
    Vec3 shadowCentre_, shadowSun_;
    Mat4 shadowMatrix_;

    // The city is drawn here, then copied to the window.
    GLuint target_ = 0, resolved_ = 0; ///< framebuffers; the second one is only for antialiasing
    std::array<GLuint, 3> targetBuffers_{}; ///< colour, depth, resolved colour
    int targetWidth_ = 0, targetHeight_ = 0, targetSamples_ = -1;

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
    GLuint waterTexture_ = 0, earthTexture_ = 0;                 ///< idem
    std::vector<std::int16_t> heights_;
    std::vector<std::uint16_t> attributes_; ///< as in attributeTexture_; 0x100 in the second one: dug out
    // The engine digs by blocks of 16 x 16 cells (GSystem.dll, FUN_100d6ab0).
    static constexpr std::uint32_t kBlockShift = 4;
    std::vector<std::uint8_t> dug_; ///< per block
    std::uint32_t blocksX_ = 0, blocksZ_ = 0;
    GLuint earthVao_ = 0, earthVertices_ = 0;
    GLsizei earthCount_ = 0;
    std::uint32_t mapWidth_ = 0, mapDepth_ = 0;
    float cellSize_ = 3.0f;
};

} // namespace ocim
