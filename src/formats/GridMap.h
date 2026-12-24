// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedAccidents.h"
#include "formats/SavedServices.h"
#include "formats/SavedWorld.h"
#include "formats/CitizenSchedule.h"
#include "formats/SavedDriver.h"
#include "formats/SavedWalker.h"
#include "formats/SavedPassenger.h"
#include "formats/CitizenIdentity.h"
#include "formats/VehicleHistory.h"
#include "formats/VehicleMotion.h"
#include <optional>
#include <array>
#include "core/ByteReader.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ocim {

/// Contents of a .grid map. Layout: docs/formats/grid.md.
struct GridMap {
    static constexpr float kHeightUnit = 3.0f / 256.0f; ///< metres per height step
    static constexpr int kGroundLevel = 512;            ///< height of flat, unmodified ground
    static constexpr int kWaterLevel = -302;            ///< height of every floating object

    struct Cell {
        std::int16_t height = kGroundLevel;
        std::uint16_t attributes = 0;

        bool water() const { return attributes & 0x2000; }
        /// Triangles covered by an object; bit 0: -z, 1: +x, 2: +z, 3: -x.
        unsigned coverMask() const { return (attributes >> 8) & 15; }
        bool field() const { return attributes & 0x20; }
        bool yard() const { return !field() && (attributes & 0x08); }
        /// Field type (0-3), yard paving (0-7) or wear of the grass (0-7).
        unsigned surface() const { return attributes & (field() ? 3u : 7u); }
    };

    struct Item {
        std::uint16_t name = 0;     ///< index into names
        std::uint8_t rotation = 0;  ///< quarter turns, 0-3
        std::uint16_t x = 0, z = 0; ///< cell coordinates
        std::int16_t height = 0;
        std::uint32_t parent = 0;   ///< 1 + index of the item this one belongs to, 0 for none
        std::uint32_t flags = 0;
        bool timelineAdded = false; ///< transient: introduced while advancing a map before a new scenario

        unsigned textureVariation() const { return flags & 3; }
        static constexpr std::uint32_t kPart = 0x2000000;
        /// A part of its parent, such as the pillar of a bridge: they go together.
        bool part() const { return flags & kPart; }
    };

    std::uint32_t width = 0, depth = 0;
    float cellSize = 3.0f;
    std::vector<Cell> cells; ///< row-major: z * width + x
    enum class WaterKind : std::uint8_t { River, Lake, Sea };
    /// OpenCiM metadata, separate from the original terrain flags. Empty: river.
    std::vector<WaterKind> waterKinds;
    WaterKind waterKind(std::size_t cellIndex) const {
        return cellIndex < waterKinds.size() ? waterKinds[cellIndex] : WaterKind::River;
    }
    /// Assigns the connected water body at this cell. Returns its changed bounds.
    std::optional<std::array<std::uint32_t, 4>> setWaterKind(int x, int z, WaterKind kind);
    std::vector<std::string> names;
    std::vector<Item> items;
    std::vector<std::string> labels; ///< street names; see docs for how they map to items

    std::optional<SavedServices> services;
    std::optional<SavedAccidents> accidents; ///< only while there are any
    std::optional<SavedWorld> world;
    /// Preserve garage and road access lanes across a save/load, even with no active drivers.
    std::optional<bool> roadAccess;
    bool usesRoadAccess() const { return roadAccess.value_or(!nativeVehicles.empty() || !drivers.empty()); }
    std::optional<std::vector<SavedWalker>> strollers;
    std::uint64_t pedestrianRandomState = 1;
    std::vector<SavedDriver> drivers;
    std::vector<SavedWalker> walkers;
    std::vector<SavedPassenger> passengers;
    std::vector<CitizenIdentity> citizenIdentities;
    std::vector<CitizenSchedule> citizenSchedules;
    /// Original-format records, retained separately from OpenCiM snapshots.
    struct NativeCitizen {
        std::uint32_t id=0, flags=0, plan=0, timer=0;
        std::uint32_t home=0xffffffffu, work=0xffffffffu, start=0xffffffffu, target=0xffffffffu;
        std::uint32_t walker=0, vehicle=0;
        std::uint32_t waitingStop=0, lineVehicle=0, routeCursor=0;
        std::uint32_t waited=0;
        std::uint32_t characterChoice=0xffffffffu;
        std::uint32_t ownedChoice=0xffffffffu;
        std::vector<std::uint32_t> routeStops; ///< 1-based global stop references
    };
    std::vector<NativeCitizen> nativeCitizens;
    struct NativeVehicle {
        std::string model;
        float distance=0, speed=0; ///< metres along segment, cells/second
        std::uint32_t current=0, next=0;
        std::uint32_t nextUnit=0, leader=0; ///< 1-based references in the vehicle table
        std::vector<std::uint32_t> routeAhead; ///< original packed references toward the destination
        struct FlightSegment {
            Vec3 from, to, fromTangent, toTangent;
            float length=0, speedLimit=0;
        };
        std::vector<FlightSegment> flight; ///< private dynamic segments of an aircraft's route
    };
    std::vector<NativeVehicle> nativeVehicles;
    std::vector<std::string> nativeComposition(std::uint32_t head) const;
    struct NativeWalker {
        std::string model;
        Vec3 position;
        float yaw=0; ///< original angle, converted to OpenCiM orientation
        Vec3 origin={}, target={};
        float pause=0, phase=0;
        std::uint64_t random=1;
        bool runtime=false, moving=false;
        std::vector<Vec3> route = {}; ///< remaining native quarter-cell waypoints, next at the back
    };
    std::vector<NativeWalker> nativeWalkers;
    /// Animal poses retained independently of the citizen pavement network.
    std::optional<std::vector<NativeWalker>> animals;
    std::uint32_t citizenDrivers = 0;
    std::uint32_t citizens = 0; ///< population of a saved game, 0 on plain maps

    /// A transport line of a saved game.
    struct SavedLine {
        struct Vehicle {
            std::uint32_t lastStop = 0;      ///< index into stops
            std::vector<std::string> units;  ///< object names, the leading one first
            float attractiveness = 0;        ///< the model's $attractiveness times the vehicle's condition
            float distance = 0;              ///< metres driven since it was bought
            std::optional<VehicleHistory> history = std::nullopt;
            std::optional<VehicleMotion> motion = std::nullopt;
            std::uint32_t nativeVehicle=0, nativeNextStop=0, nativeStandingStop=0, nativeCarried=0;
            float nativeTimer=0;
        };
        std::uint32_t type = 0; ///< 0 bus, 1 tram, 2 metro, 3 boat, 4 helicopter
        bool active = false;
        int serviceStart = 0, serviceEnd = 0; ///< OpenCiM extension; equal means 24 h
        float ticket = 0; ///< price in cents, 380 for a bus in gamedata.script
        std::vector<std::uint32_t> stops; ///< indices into items, in order
        std::vector<Vehicle> vehicles;
        struct History {
            bool closed=true, serviceOpen=true, customTicket=false;
            std::uint64_t carried=0, changed=0;
            double waited=0;
            struct Use { std::uint32_t item=0; std::uint64_t carried=0; double waited=0; };
            std::vector<Use> use;
        };
        std::optional<History> history;
        History nativeHistory;

    };
    std::vector<SavedLine> lines;

    const Cell& cell(std::uint32_t x, std::uint32_t z) const { return cells[std::size_t(z) * width + x]; }

    static GridMap parse(ByteView data);
    /// The map as a .grid file: cells, objects, labels, lines and optional
    /// OpenCiM line-vehicle history/motion, passengers and citizen walks.
    /// Also retains drivers, idle plans, decorative traffic and service state.
    Bytes write() const;
};

} // namespace ocim
