// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "vfs/Vfs.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ocim {

/// The seven kinds of citizens, in the order of the game's scripts.
enum class Citizen : std::uint8_t { BlueCollar, WhiteCollar, Business, Student, Tourist, Pensioner, Unemployed };
inline constexpr std::size_t kCitizenKinds = 7;
/// Index of a GRID_CITIZEN_* constant, or -1.
int citizenKind(std::string_view constant);

/// Reasons to go to a building: the GRID_VISIT_* constants.
enum class Visit : std::uint8_t { None, Shopping, Leisure, Government, Delivery, Emergency, HeavyIndustrial, Injury, Fire, Police, Army };
inline constexpr std::size_t kVisitKinds = 11;
Visit visitKind(std::string_view constant);

/// Where citizens live, work and go, as a building's script declares it.
struct Places {
    /// Jobs that include trips for work, such as deliveries.
    struct Duty {
        Visit visit = Visit::None;
        std::uint16_t jobs = 0;
    };
    std::array<std::uint16_t, kCitizenKinds> homes{}, works{};
    std::array<Duty, kCitizenKinds> duties{};
    std::array<std::uint16_t, kVisitKinds> visits{};
    /// Kinds of citizens who never come as visitors, a bit each (preventVisitors, FUN_100e8610).
    std::uint8_t barred = 0;
    /// addVisitPlaces(kind, count, open, period): the building takes shoppers,
    /// visitors and people on errands only `open` days in every `period`, each
    /// building at its own phase (FUN_100d18f0, FUN_100ce5d0, `+0x3c0`). 0: always.
    std::uint16_t open = 0, period = 0;
    std::uint16_t visitors(Visit v) const { return visits[static_cast<std::size_t>(v)]; }

    bool any() const;
    static Places parse(std::string_view script);
};

/// What a map needs to know about one named object, gathered from the game's
/// environment scripts and from the .script file next to the mesh.
struct ObjectDef {
    std::string name;
    std::string category;  ///< group given to loadBuilding or loadProp, e.g. "industry"
    std::string meshPath;  ///< .object file that provides the geometry
    int width = 1, length = 1;     ///< footprint in cells, before rotation
    std::string type;              ///< GRID_ITEM_* constant, as written in the script
    /// Roads and rails: the ways out, 8 bits per kind (small, large, avenue from the
    /// lowest byte), one bit per direction 45 degrees apart.
    std::uint32_t connections = 0;
    /// this.connections2: the ways out that cross the map's edge (port pieces) or,
    /// on bridges and tunnels, those of their ends; the model's second key.
    std::uint32_t connections2 = 0;
    /// The flags the engine finds a model by (FUN_100ba260, flags & 0xcf0f0):
    /// slopes, GRID_ITEM_CROSS_TRACK, _STOP, _BRIDGE, _TUNNEL, _SPECIAL0 and 1.
    std::uint32_t keyFlags = 0;
    bool covers = false;           ///< hides the terrain below (GRID_ITEM_COVER)
    /// The footprint mask next to the mesh (name.bmp), 4 pixels a cell, first
    /// column at the model's +x end: 0 where the item leaves the ground open,
    /// such as the well of a metro entrance's stairs. Read for paved tunnels.
    std::vector<std::uint8_t> groundMask;
    int groundMaskWidth = 0, groundMaskHeight = 0;
    bool paved = false;            ///< gets a paved base (GRID_ITEM_ENABLE_BASE)
    bool stop = false;             ///< where a line stops, such as a metro platform (GRID_ITEM_STOP)
    bool hasDiagonalShape = false; ///< footprint is cut along diagonals
    /// this.diagonals: how far each corner is cut, a nibble per corner (and
    /// four more that trim the cuts along the sides), as the engine reads it.
    std::uint32_t diagonals = 0;
    bool concave = false; ///< GRID_ITEM_CONCAVE: the corners are cut square instead (junctions)
    /// Cells from the item's corner to the node where the engine lays a track
    /// piece (offsetx, offsetz). Not used to place what the maps store.
    int offsetX = 0, offsetZ = 0;
    /// this.variation: models of one type told apart, such as Tokyo's monorail
    /// (GRID_ITEM_ELEVATED_METRO and GRID_ITEM_SMALL_TRAM, variation 1).
    int variation = 0;
    /// GRID_ITEM_SLOPE_1p16 to 1p2 as the engine numbers them: 0x10, 0x20, 0x40, 0x80.
    std::uint32_t slope = 0;
    bool tunnel = false, bridge = false; ///< GRID_ITEM_TUNNEL, GRID_ITEM_BRIDGE
    bool optional = false;               ///< GRID_ITEM_OPTIONAL: left out where something is in the way
    bool align4 = false;                 ///< GRID_ITEM_ALIGN_4: placed on the grid of 4 cells (docks)
    bool disableTram = false;            ///< GRID_ITEM_DISABLE_TRAM: the rails tool cannot go there (ramps, a level crossing)
    bool hiddenFar = false;              ///< GRID_ITEM_HIDE_LOD: not drawn where the lighter meshes are
    /// Cells above and below the item's height. The engine's gsGridObject
    /// starts with height 1 and negHeight 0 (its constructor), kept where the
    /// script says nothing.
    int height = 1, negHeight = 0;
    /// this.flags as the engine reads it: the GRID_ITEM_* bits ORed together.
    std::uint32_t flags = 0;
    /// this.type as the engine's number (GRID_ITEM_SMALL_ROAD 2, ..., GRID_ITEM_BUILDING 20).
    int typeCode = 0;
    /// The cells the grid gives the item, from its script's width and length.
    /// The same as width and length, but for a variant turned by 45 degrees
    /// made from another mesh: the engine runs that mesh's script for it
    /// (loadGridObject with a fallback), so its cells are the script's.
    int gridWidth = 1, gridLength = 1;
    /// The walk map (name.bmp next to the mesh), the conflict test's masks:
    /// per cell, 16 quarter-cell codes of 2 bits (row by row), 2 pavement,
    /// 3 open ground, 1 crossing, 0 nothing. Read when first needed.
    std::string walkPath; ///< the walk map's file: name.bmp next to the item's own .object
    struct WalkMap {
        bool read = false;
        std::vector<std::uint32_t> words; ///< gridWidth x gridLength, empty without a map
    };
    mutable WalkMap walk;
    /// What the script's onPlace adds with the item, in its own cells: a named
    /// object (x, y in cells, z, quarter turns) or a track piece of a type
    /// (x, y, z, connections). Only the literal entries: loops are the caller's.
    struct Child {
        std::string name; ///< object name, or the GRID_ITEM_* type of a track
        bool track = false;
        float x = 0, y = 0, z = 0;
        std::uint32_t value = 0; ///< quarter turns, or connections for a track
        int variation = 0;       ///< a track's variation, `type | (variation << 16)`
    };
    std::vector<Child> children;
    std::array<std::string, 3> variationMaterials;

    /// Palette the engine picks a tint from. The alpha channel of the diffuse
    /// map is then a tint mask instead of transparency, except for foliage.
    std::string colorMap;

    /// Materials the script switches to additive blending (lamp glow).
    std::vector<std::string> additiveMaterials;

    /// Variant turned by 45 degrees that the engine derives from another mesh.
    /// width/length are then counted in diagonal steps.
    bool generatedDiagonal = false;
    float scaleX = 1, scaleZ = 1;

    // Vehicles and people. A vehicle's speed multiplies the limit of the road;
    // people's speed is in metres per second.
    float speed = 1, acceleration = 1;
    float braking = 0.5f; ///< this.braking, the engine's default (FUN_100f04e0)
    float frontOffset = 0, rearOffset = 0; ///< metres from the origin to the bumpers
    /// Metres from the origin to the points that follow the way (bogies,
    /// axles, couplings): the engine sets the unit between them (FUN_10106ea0).
    /// Both under 0.11: the unit has none.
    float frontAnchor = 2, rearAnchor = 2;
    /// this.loadSkeleton and its "default" animation (doors, propellers), in the object's folder.
    std::string skeleton, animation;
    /// Seconds of that animation: doors opening from doorOpenStart for
    /// doorOpenLen, closing from doorCloseStart for doorCloseLen. The second
    /// set is for stops flagged on the other side (doorOpenStart2...). A
    /// length of 0: no doors.
    struct DoorTimes { float openStart = 0, openLen = 0, closeStart = 0, closeLen = 0; };
    DoorTimes doorTimes, doorTimes2;
    /// new_sound(this) of a vehicle: engineSound, moveSound...
    struct Sound {
        std::string path;
        float volume = 1, minDistance = 50, maxDistance = 300;
        bool any() const { return !path.empty(); }
    };
    Sound engineSound, moveSound, moveTunnelSound, doorOpenSound, doorCloseSound, hornSound, bellSound;
    Places places;
    bool parking = false;                  ///< has GRID_PATH_PARK lanes

    // What a vehicle of the player has besides.
    int capacity = 0;                  ///< passengers, without the trailers
    int originalCapacity = -1;         ///< before realistic capacity, including zero-place trailers
    /// Doors of the unit, from its paths "doorR0-enter", "doorR1-exit"...:
    /// each door counted once, and those that people may enter by.
    int doors = 0, entrances = 0;
    /// Those paths as the script lays them, in the unit's own metres: people
    /// walk them from `from` to `to`, into the unit by an entrance ("-enter"),
    /// out of it by an exit ("-exit").
    struct DoorPath {
        bool enter = false;
        Vec3 from, to;
    };
    std::vector<DoorPath> doorPaths;
    int price = 0;                     ///< in cents, before inflation; also for stops
    bool priced = false;               ///< the script sets $price, even to 0
    int transport = -1;                ///< $type: 0 bus, 1 tram, 2 metro, 3 boat, 4 helicopter, 7 trolleybus
    std::string displayName;           ///< name of a text, such as "$vehicle_bus01"
    std::vector<std::string> trailers; ///< object names
    std::vector<bool> trailerTurned;   ///< the second value of each: the unit faces backwards (the end cab of a metro)
    int trailerTransport = -1;         ///< a trailer of a line vehicle: that vehicle's $type (-1 for none)
    float fuel = 0, electricity = 0;   ///< units used a month
    float reliability = 0, attractiveness = 0;
    int maintenance = 0;               ///< stops: $maintenanceCost, cents a month at level 100
};

/// One argument of a script call. A quotient of two numbers counts as a
/// literal; anything else that is not one gives monostate.
using ScriptValue = std::variant<std::monostate, std::string, double>;
struct ScriptCall {
    std::string function;
    std::vector<ScriptValue> args;
    std::vector<std::string> raw; ///< the same arguments as written
};

/// Finds `.function(...)` calls with their literal arguments. This is a text
/// scan, not an interpreter: it is sufficient for the environment scripts
/// because they are plain lists of calls without control flow.
std::vector<ScriptCall> scanCalls(std::string_view source);
/// Source with // and /* */ comments blanked out, string literals preserved.
std::string stripComments(std::string_view source);
/// Right-hand side of `name = ...;`, trimmed, or "".
std::string scanAssignment(std::string_view source, std::string_view name);

/// A vehicle on sale, and the years between which it is.
struct PlayerVehicle {
    std::string name;
    int from = 0, to = 9999;
    int fromMonth = 1, fromDay = 1, toMonth = 12, toDay = 31;
};

/// A building of a location's envsets, for the building menu that lists
/// those of every location (an OpenCiM addition): the original lists only
/// the buildings of the map's location.
struct LocationBuilding {
    std::string location;  ///< folder of the location, e.g. "france"
    std::string category;  ///< as given to loadBuilding, e.g. "commercial"
    std::string name;      ///< the name it has in this catalog
    std::string model;     ///< "/" and the path of its mesh, without ".object"
    int width = 0, length = 0, targetWidth = 0, targetLength = 0; ///< the sizes for its diagonal form
    bool foreign = false;  ///< added by OpenCiM: not in the map's own location
};

class ObjectCatalog {
public:
    /// Loads the objects available on a map, as its location script lists them.
    static ObjectCatalog forMap(const Vfs& vfs, std::string_view mapPath);
    /// The objects of a location (a folder of metro/locations), as a new map of the editor has them.
    static ObjectCatalog forLocation(const Vfs& vfs, const std::string& location);

    const ObjectDef* find(const std::string& name) const;
    /// The same, to change: what the options of the game alter (capacities).
    ObjectDef* edit(const std::string& name);
    /// Objects of a GRID_ITEM_* type, by name.
    std::vector<const ObjectDef*> ofType(std::string_view type) const;
    /// Names given to loadAIVehicle, such as "era3-sedan-01".
    const std::vector<std::string>& trafficVehicles() const { return trafficVehicles_; }
    const std::vector<PlayerVehicle>& playerVehicles() const { return playerVehicles_; }
    /// Names of the pedestrians, such as "era3-student-male".
    const std::vector<std::string>& pedestrians() const { return pedestrians_; }
    std::size_t size() const { return defs_.size(); }
    const std::unordered_map<std::string, ObjectDef>& all() const { return defs_; }
    const std::string& location() const { return location_; }
    /// The buildings of every location, the map's own first. A building of
    /// another location whose model this catalog has already keeps its
    /// name; any other is added as "location:name".
    const std::vector<LocationBuilding>& locationBuildings() const { return locationBuildings_; }

private:
    void addAllLocations(const Vfs& vfs);
    void addBuilding(const Vfs& vfs, const std::string& category, const std::string& name, const std::string& model,
                     int width, int length, int targetWidth, int targetLength);
    void loadEnvironment(const Vfs& vfs, const std::string& scriptPath);
    void add(const Vfs& vfs, const std::string& name, const std::string& mesh);
    void addDiagonal(const Vfs& vfs, const std::string& name, const std::string& mesh, const std::string& source,
                     int width, int length, int targetWidth, int targetLength);

    std::unordered_map<std::string, ObjectDef> defs_;
    std::unordered_map<std::string, int> trailerOf_; ///< trailer names, with the $type of the vehicle that pulls them
    std::string location_;
    std::vector<std::string> trafficVehicles_, pedestrians_;
    std::vector<PlayerVehicle> playerVehicles_;
    std::vector<LocationBuilding> locationBuildings_;
};

} // namespace ocim
