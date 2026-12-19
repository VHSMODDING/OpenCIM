// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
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
    bool paved = false;            ///< gets a paved base (GRID_ITEM_ENABLE_BASE)
    bool stop = false;             ///< where a line stops, such as a metro platform (GRID_ITEM_STOP)
    bool hasDiagonalShape = false; ///< footprint is cut along diagonals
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
    int height = 0, negHeight = 0;       ///< cells above and below the item's height; 0 when the script says nothing, as in the engine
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
    float frontOffset = 0, rearOffset = 0; ///< metres from the origin to the bumpers
    Places places;
    bool parking = false;                  ///< has GRID_PATH_PARK lanes

    // What a vehicle of the player has besides.
    int capacity = 0;                  ///< passengers, without the trailers
    /// Doors of the unit, from its paths "doorR0-enter", "doorR1-exit"...:
    /// each door counted once, and those that people may enter by.
    int doors = 0, entrances = 0;
    int price = 0;                     ///< in cents, before inflation; also for stops
    bool priced = false;               ///< the script sets $price, even to 0
    int transport = -1;                ///< $type: 0 bus, 1 tram, 2 metro, 3 boat, 4 helicopter, 7 trolleybus
    std::string displayName;           ///< name of a text, such as "$vehicle_bus01"
    std::vector<std::string> trailers; ///< object names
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

private:
    void loadEnvironment(const Vfs& vfs, const std::string& scriptPath);
    void add(const Vfs& vfs, const std::string& name, const std::string& mesh);
    void addDiagonal(const Vfs& vfs, const std::string& name, const std::string& mesh, const std::string& source,
                     int width, int length, int targetWidth, int targetLength);

    std::unordered_map<std::string, ObjectDef> defs_;
    std::string location_;
    std::vector<std::string> trafficVehicles_, pedestrians_;
    std::vector<PlayerVehicle> playerVehicles_;
};

} // namespace ocim
