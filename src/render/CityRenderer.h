// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/ObjectMesh.h"
#include "formats/Skeleton.h"
#include "game/City.h"
#include "game/ParticleEffect.h"
#include "game/Lighting.h"
#include "game/VehicleAnimation.h"
#include "game/WalkCycle.h"
#include "game/WaterSurface.h"
#include "render/Bloom.h"
#include "render/Camera.h"
#include "render/Shader.h"
#include "render/TextureCache.h"
#include "sim/Agent.h"

#include <array>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ocim {

/// OpenCiM's own sky and weather (the Remastered menu). The defaults are the
/// original's picture: plain fog colour behind the city, nothing falling.
struct Atmosphere {
    bool sky = false;          ///< a sky with sun, clouds and stars rather than the fog colour
    Vec3 zenith{0.30f, 0.47f, 0.80f};
    Vec3 sunDirection{0.49f, 0.78f, 0.38f}; ///< actual sun, below the horizon at night
    float clouds = 0;          ///< cover, 0 to 1
    float rain = 0, snow = 0;  ///< falling, 0 to 1
    float mist = 0;
    float wind = 1;            ///< 1: the breeze of the original's trees (trees.shader)
    float wetness = 0, snowCover = 0;
    float puddles = 0, heavy = 0; ///< standing water and heavy rain, 0 to 1
    float flash = 0;           ///< lightning
    float spring = 0, autumn = 0, bare = 0, dry = 0; ///< the year on trees and grass
    bool windows = false;      ///< at night, lights in the windows of buildings that have no light map
    bool headlights = false;   ///< at night, lights of the vehicles on their way
    float windowShare = 0.62f; ///< share of those windows lit
    float windowParty = 0;     ///< weekend party envelope, 0 to 1
    float windowNight = 0;     ///< seed shared by an evening and its next morning
    int landmarkLight = 0;     ///< landmarks at night: 0 dark, 1 subdued, 2 full architectural lighting
    bool landmarkBeacon = false; ///< its turning beacon at the top
    bool newYear = false;      ///< pink/violet lighting and fireworks, 1 January 00:00-01:00
    float sparkle = 0;         ///< its sparkling, 0 to 1
};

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
    float fogStrength = 1.0f;
    bool weatherFog = false; ///< aerial views look through less of the ground-level haze
    bool overview = false;   ///< retain the street network while reducing small details
    Lighting light;
    float detail = 1.0f; ///< larger values keep small objects visible further away
    float agentDistance = 1.0f; ///< larger values keep vehicles and people visible further away
    /// GRID_VIEW_UNDERGROUND: only the GRID_ITEM_TUNNEL objects and what moves
    /// below the ground, in earth dug out around them.
    bool underground = false;
    Atmosphere atmosphere;
    /// The original's "HDR lighting": the scene lit linearly, as the game's
    /// shaders do, in a floating point picture finished by Bloom.
    bool hdr = false;
    bool waterReflections = false; ///< the city mirrored in the water (OpenCiM's)
    bool waterDisturbances = true; ///< moving hulls inject waves; off while the simulation is paused
    BloomParams bloom;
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
    /// The HDR lighting's exposure starts over (a new city, as a new bloom effect).
    void resetExposure() { if (bloom_) bloom_->reset(); }
    /// A model that agents refer to by index; `walk` is set for people.
    struct AgentKind {
        const ObjectDef* def = nullptr;
        const WalkCycle* walk = nullptr;
        bool fixed = false; ///< stands still like the map's objects (rails, tracks, stops): culled as they are
        const VehicleAnimation* motion = nullptr; ///< poses of a vehicle's doors or loop, Agent::frame from 1
        const ObjectMesh* mesh = nullptr;         ///< the model when it is not in the game files (def->meshPath names it)
    };
    /// Call after setCity(). What the kinds point to is only read here.
    void setAgentKinds(const std::vector<AgentKind>& kinds);
    void setAgents(const std::vector<Agent>& agents);
    /// The particles of the effects (the fires' flames, sparks and smoke), as
    /// ParticleField gives them, with its emitters (their picture and blending).
    void setParticles(const std::vector<Particle>& particles, const std::vector<ParticleField::Flat>& emitters);
    /// The ways of the lines shown, drawn over the city (metro/shaders/path).
    void setLinePaths(const std::vector<LinePath>& paths);
    /// The ground changed in these cells: first x and z, then those after the last.
    void updateGround(const City& city, const std::array<std::uint32_t, 4>& cells);
    /// Stops drawing an object of the map, by its index in GridMap::items.
    void hideItem(std::uint32_t item);
    /// Objects of the map shown in red, by their index in GridMap::items; the others no longer are.
    void previewReplacements(const std::unordered_set<std::uint32_t>& items);
    void markItems(const std::vector<std::uint32_t>& items);
    /// Objects of the map with a colour laid over them (a data mode of the
    /// small map): items and 0xAARRGGBB, the alpha saying how much. The others lose theirs.
    void overlayItems(const std::vector<std::pair<std::uint32_t, std::uint32_t>>& items);
    /// Shows one .object file alone. Returns its radius in metres.
    float setSingleObject(const std::string& meshPath, bool emergencyPreview = false);
    void clear();

    /// Models placed freely, as a 3D scene of the interface has them (the
    /// trams of the main menu). Replaces those of the last call. `tint`
    /// colours them all (colorize); cut-out textures stay cut out.
    struct Loose {
        std::string mesh;
        Vec3 position;
        float yaw = 0;
        Vec3 tint{1, 1, 1};
    };
    void setLoose(const std::vector<Loose>& objects);
    /// Draws the objects only, over what the window already shows, in the
    /// rectangle at `x`, `y` (pixels from the bottom left).
    RenderStats drawOver(const Camera& camera, int x, int y, int width, int height, const RenderOptions& options);

    RenderStats draw(const Camera& camera, int width, int height, float seconds, const RenderOptions& options);

    /// Draws the city as `camera` sees it into the bottom left `width` x
    /// `height` pixels of a picture of `textureWidth` x `textureHeight`, as the
    /// game's render targets are, and gives that picture's GL texture. Call it
    /// after draw(): it uses the shadows of the main view.
    GLuint drawToTexture(const Camera& camera, int textureWidth, int textureHeight, int width, int height, float seconds, const RenderOptions& options);

    /// Draws the loose models alone (setLoose) into a picture of `width` x
    /// `height` on a clear background, and reads it back: RGBA bytes, rows
    /// from the bottom.
    std::vector<std::uint32_t> drawLooseToPixels(const Camera& camera, int width, int height, const RenderOptions& options);

private:
    GLuint shotTarget_ = 0, shotTexture_ = 0, shotDepth_ = 0;
    int shotWidth_ = 0, shotHeight_ = 0;
    void drawScene(const Camera& camera, float aspect, float seconds, const RenderOptions& options, GLuint shadowMap, RenderStats& stats);
    GLuint lastShadows_ = 0;
    GLuint snapTarget_ = 0, snapTexture_ = 0, snapDepth_ = 0;
    int snapWidth_ = 0, snapHeight_ = 0;

    struct Instance {
        float x, y, z, yaw, scaleX, scaleZ, pitch, red, green, blue;
        float overlay[4] = {0, 0, 0, 0}; ///< colour laid over, and how much
        float lights = 0; ///< moving road vehicle: front and rear bits
    };
    struct BeaconLens {
        std::array<float, 4> uv;
        Vec3 color;
    };
    struct BeaconSource {
        Vec3 position, color;
        bool valid = false;
    };
    struct Part {
        GLsizei count = 0;
        std::uint32_t first = 0;
        GLuint diffuse = 0, occlusion = 0;
        GLuint normal = 0, specular = 0, illumination = 0; ///< 0: none
        /// Where colorize paints, when the diffuse map's alpha only cuts holes
        /// (DXT1): the alpha of the normal map, made from the model's colour
        /// mask (the materials' "_c.png" or "_colormask.png" source).
        GLuint paintMask = 0;
        std::string windowSpecular; ///< source for Remastered window masks
        GLuint windows = 0;
        std::array<float, 4> headlampUv{}, headlampUv2{}; ///< authored lenses missing from the specular atlas
        GLuint signMask = 0;
        int signStyle = 0; // 1 authored sign, 2 chasing marquee, 3 restaurant
        std::shared_ptr<const RotorRig> rotors;
        float signFrameRate = 0; ///< Tokyo's four-row animated advertisement atlas
        int windowThreshold = 155;
        enum class Pass { Opaque, Decal, Blend, Additive } pass = Pass::Opaque;
        bool alphaTest = false, tinted = false, swapUv = false;
        bool seasonalLeaves = false;
        bool winterCanopy = false; ///< the birch has no usable bare-branch crown
        float snowRetention = 1;
        /// Of a way: 4 roadway, 3 sidewalk, 1 grass verge (the classes of
        /// Pfahli's OpenCiM surface map); 0 anything else.
        int surface = 0;
        std::vector<BeaconLens> beaconLenses;
        float opacity = 1;
        Vec3 color{1, 1, 1};
    };
    struct GpuMesh {
        GLuint vao = 0, vertices = 0, indices = 0;
        std::vector<SubMesh> subMeshes;
        Vec3 center;
        Vec3 boundsMin, boundsMax;
        float radius = 0;
        std::size_t triangles = 0;
        bool hasUv2 = false;
    };
    static constexpr float kMark = 4; ///< added to the tint of what is shown in red
    std::unordered_map<std::uint32_t, float> previewHeights_;
    std::vector<std::uint32_t> marked_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> overlaid_;
    std::unordered_map<std::uint32_t, std::pair<std::size_t, std::size_t>> itemInstance_; ///< item: batch, instance
    struct Batch {
        const GpuMesh* mesh = nullptr;
        std::vector<Part> parts;
        std::vector<Instance> instances;
        struct Bounds { Vec3 center; float radius; };
        std::vector<Bounds> staticBounds;
        std::size_t firstVisible = 0, visible = 0;
        bool agents = false;
        bool roadVehicle = false;
        bool emergencyVehicle = false;
        bool rotatingBeacon = false;
        bool vintageFireEngine = false;
        std::array<float, 4> classicHeadlamps{}; ///< actual lens faces, independent of chrome/specular textures
        bool steamLocomotive = false;
        std::array<BeaconSource, 2> beacons;
        int cabinKind = 0; ///< 0 land, 1 aircraft, 2 boat
        bool publicVehicle = false; ///< passenger cabin can be lit in Remastered
        bool streetLamp = false;
        struct RideAnimation {
            Mesh mesh;
            Skeleton skeleton;
            Animation animation;
            std::vector<Mat4> restMatrices;
            GpuMesh* gpu = nullptr;
            float speed = 1;
        };
        std::shared_ptr<RideAnimation> ride;
        bool amusement = false;
        bool station = false;
        bool residential = false;
        bool cathedral = false;
        bool notreDame = false;
        bool monument = false;
        bool arc = false;
        bool obelisk = false;
        LouvreModel louvre = LouvreModel::None;
        LandmarkModel landmark = LandmarkModel::None;
        std::size_t projectorRig = 0; // 1-based index, shared with the detailed mesh at distance
        std::vector<Vec3> lampAnchors; ///< separate bulbs on double-arm streetlights
        Vec3 lampAnchor; ///< bulb position in the model's own coordinates
        float lampRadius = 0; ///< negative for more neutral electric light
        bool hiddenFar = false;      ///< see RenderOptions::lightModels
        bool light = false;          ///< lighter version: its instances are chosen by cull() each time
        std::size_t lightBatch = 0;  ///< where the lighter version is, 0: none (always after its model)
        bool tunnel = false;         ///< GRID_ITEM_TUNNEL: what the underground view shows
        bool fixed = false;          ///< of the agents: a piece that stands, culled as the map's objects
        float reach = 0;             ///< half the footprint's diagonal, in metres
        enum class Kind : std::uint8_t { Other, Building, Tree, Way, Vehicle, Person } kind = Kind::Other;
    };
    /// What cull() keeps.
    struct View {
        Frustum frustum;
        const Vec3* eye = nullptr;
        /// Smallest radius, as a share of the distance to `eye`, or in metres without one.
        float minimumSize = 0;
        float minimumAgent = 0;
        float minimumStructural = -1; ///< building and road silhouettes in overview views
        bool objects = true, agents = true;
        float lightDistance = 1e9f; ///< lighter models from there on; 0 for all
        bool underground = false;
    };
    struct ShadowMap { GLuint texture = 0, target = 0; };

    const GpuMesh* loadMesh(const std::string& path);
    /// `mesh`: the main or the lighter one of `object`; `vertices`: its own, or a pose.
    void upload(GpuMesh& target, const ObjectMesh& object, const Mesh& mesh, const std::vector<Vertex>& vertices);
    std::vector<Part> loadParts(const GpuMesh& mesh, const std::string& meshPath, const ObjectDef* def, unsigned variation, bool tint = false);
    void drawTerrain(const Camera& camera, const Frustum& frustum, RenderStats& stats, bool fillGaps = false);
    void drawWater(float seconds, bool underground, const Camera& camera, RenderStats& stats);
    void updateWaterTerrain(const GridMap& map);
    /// Blocks dug out for the underground view, from the tunnels there are now.
    void updateDug();
    void drawEarth(RenderStats& stats);
    float surface(float x, float z) const;
    float lid(float x, float z) const; ///< height of the ground at a cell corner near there
    void cull(const View& view, RenderStats& stats);
    void bindInstances(const Batch& batch) const;
    /// Brings the shadows up to date and gives the map to read, 0 for none.
    GLuint updateShadows(const Camera& camera, const RenderOptions& options, RenderStats& stats, float seconds);
    bool shadowsUsable(const Camera& camera, float needed, const RenderOptions& options) const;
    void drawCasters(RenderStats& stats, float seconds);
    /// The ways seen from above around the camera, as their surface class: where
    /// the ground's water finds the kerb. Drawn again when the camera has moved
    /// far or the ways changed, and only while the ground is wet.
    void updateSurfaceMap(const Camera& camera, RenderStats& stats);
    GLuint surfaceTexture_ = 0, surfaceTarget_ = 0, surfaceDepth_ = 0;
    /// Baked from it once per drawing: the distances to the kerb, so that the
    /// ground reads one texel instead of 40.
    GLuint surfaceInfo_ = 0, surfaceInfoTarget_ = 0;
    Mat4 surfaceMatrix_;
    Vec3 surfaceCentre_;
    bool surfaceValid_ = false;
    void resizeShadows(int size);
    void resizeTarget(int width, int height, int samples, bool hdr);
    void deleteTarget();
    void drawObjects(bool translucent, const RenderOptions& options, RenderStats& stats);
    void updateStreetLights();
    void configureLandmarkProjectors(Batch& batch);
    void setLandmarkProjectors(const Batch& batch, bool enabled);
    void configureStreetLamp(Batch& batch, const ObjectDef* def);
    static std::vector<BeaconLens> beaconAtlas(const std::string& meshPath, const std::string& diffuse);
    void configureEmergencyVehicle(Batch& batch, const std::string& meshPath);
    void updateEmergencyLights(const Camera& camera, float seconds, const RenderOptions& options);
    void setCommon(const Shader& shader, const Mat4& viewProjection, const Camera& camera, const RenderOptions& options, bool shadows) const;
    void drawSky(const Camera& camera, float aspect, float seconds, const RenderOptions& options);
    void applyLandmarkGlow(const RenderOptions& options, RenderStats& stats);
    void drawLandmarkEffects(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats);
    void drawLampHalos(const Camera& camera, const Mat4& viewProjection, const RenderOptions& options, RenderStats& stats);
    void drawLinePaths(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats);
    void drawPrecipitation(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats);
    /// The particles as the game's shaders/particles draw them: pictures
    /// facing the camera, lit by the ambient light, blended or added.
    void drawParticles(const Camera& camera, const Mat4& viewProjection, const RenderOptions& options, RenderStats& stats);
    struct ParticleGroup {
        std::string texture;
        bool additive = false;
        std::vector<std::array<float, 9>> particles; ///< position, size, orient, rgba
    };
    std::vector<ParticleGroup> particleGroups_;
    GLuint particleVao_ = 0, particleBuffer_ = 0;
    static Batch::Kind kindOf(const ObjectDef* def);
    /// The kind a batch is culled as: kindOf, with tram rails and metro tracks
    /// kept as far as the roads they lie on or beside.
    static Batch::Kind cullKind(const ObjectDef* def);

    const Vfs& vfs_;
    TextureCache& textures_;
    Shader pathShader_;
    struct PathDraw {
        GLint first = 0;
        GLsizei count = 0;
        std::uint32_t color = 0;
        float pulse = 0;
    };
    std::vector<PathDraw> paths_;
    GLuint pathVao_ = 0, pathBuffer_ = 0;
    Shader surfaceShader_, surfaceBakeShader_, sprayShader_, objectShader_, terrainShader_, waterShader_, shadowShader_, earthShader_, skyShader_, fallShader_, lampHaloShader_, sparkleShader_, beaconShader_, fireworksShader_, particleShader_, landmarkGlowShader_, projectorShadowShader_;
    std::vector<std::array<float, 4>> boatWakes_;
    WaterSurface waterSurface_;
    GLuint waterStateTexture_ = 0, waterKindTexture_ = 0, waterExposureTexture_ = 0;
    std::vector<std::uint8_t> waterKinds_;
    struct Projector {
        Vec3 position, colour, festive;
        float range = 0;
        Mat4 matrix;
    };
    struct ProjectorRig {
        const GpuMesh* mesh = nullptr;
        std::vector<Projector> lamps;
        GLuint shadows = 0;
    };
    std::vector<ProjectorRig> projectorRigs_;
    GLuint noShadows_ = 0; ///< bound to the depth samplers when there is no shadow map
    GLuint glowTarget_ = 0, glowTexture_ = 0;
    bool glowHdr_ = false;
    int glowWidth_ = 0, glowHeight_ = 0;
    GLuint emptyVao_ = 0;
    GLuint fallVao_ = 0, fallBuffer_ = 0;   ///< what falls: a quad, and a random place for each drop
    float shadowBare_ = 0; ///< bare trees of the shadows kept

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
    GLuint reflectionTarget_ = 0, reflectionTexture_ = 0, reflectionDepth_ = 0;
    int reflectionWidth_ = 0, reflectionHeight_ = 0;
    Mat4 reflectionProjection_;
    bool reflectionActive_ = false, hasWater_ = false;
    std::array<GLuint, 3> targetBuffers_{}; ///< colour, depth, resolved colour
    int targetWidth_ = 0, targetHeight_ = 0, targetSamples_ = -1;
    bool targetHdr_ = false;
    GLuint sceneTexture_ = 0; ///< the resolved picture with HDR lighting, read by bloom_
    std::unique_ptr<Bloom> bloom_;

    std::unordered_map<std::string, GpuMesh> meshes_;
    std::vector<Batch> batches_;
    std::unordered_map<std::string, std::size_t> looseBatch_; ///< see setLoose
    std::vector<std::size_t> agentBatch_; ///< first batch of each agent kind
    std::vector<Instance> visible_;
    GLuint instanceBuffer_ = 0;

    struct TerrainLod { GLsizei offset = 0, count = 0; };
    struct Chunk { Vec3 center; float radius = 0; std::uint32_t x = 0, z = 0; bool relief = false, gapSurface = false; };
    GLuint terrainVao_ = 0, terrainVertices_ = 0, terrainIndices_ = 0;
    std::array<TerrainLod, 3> terrainLods_;
    std::vector<Chunk> chunks_;
    GLuint heightTexture_ = 0, attributeTexture_ = 0; ///< owned
    GLuint streetLightTexture_ = 0; ///< four nearby lamp positions per terrain cell
    bool streetLightsDirty_ = true;
    float streetLightCell_ = 6;
    std::vector<std::array<float, 5>> streetAgentPositions_;
    /// Wet-road spray: position, yaw, speed, rear axle, half track, seed, pitch.
    std::vector<std::array<float, 9>> sprays_;
    void drawSpray(const Camera& camera, const Mat4& viewProjection, float seconds, const RenderOptions& options, RenderStats& stats);
    struct EmergencyLight { Vec3 position, color; float radius; };
    std::vector<EmergencyLight> emergencyLights_;
    GLuint groundTextureArray_ = 0; ///< owned by the texture cache
    GLuint waterTexture_ = 0, earthTexture_ = 0, baseTexture_ = 0;
    GLuint waterTexture2_ = 0, skyMap_ = 0; ///< generated ripple slopes and sky cube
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
