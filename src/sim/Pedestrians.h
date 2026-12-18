// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/City.h"
#include "sim/Agent.h"
#include "sim/RoadNetwork.h"

#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace ocim {

/// Map of the cells where people can walk.
struct Pavements {
    std::uint32_t width = 0, depth = 0;
    float cellSize = 3;
    /// Footpaths, and the parts of the road tiles that no lane touches.
    std::vector<std::uint8_t> walkable;
    /// Effort to cross a cell, 0 if impossible. Open ground costs more than
    /// pavement, and the roadway more again except at intersections.
    std::vector<std::uint8_t> cost;
    static constexpr std::uint8_t kPavement = 4, kOpen = 6, kJunction = 10, kRoadway = 20;

    static Pavements build(const City& city, const RoadNetwork& network);
    bool at(int x, int z) const {
        return x >= 0 && z >= 0 && x < static_cast<int>(width) && z < static_cast<int>(depth) && walkable[static_cast<std::size_t>(z) * width + static_cast<std::size_t>(x)];
    }
    /// Cheapest way between two cells, start excluded; empty if there is none
    /// within a reasonable detour.
    std::vector<std::uint32_t> path(std::uint32_t from, std::uint32_t to) const;
    /// Closest cell off the roadway, at most `reach` cells away.
    std::int64_t closest(Vec3 point, int reach) const;

    /// What a search keeps between calls, so that long walks cost no allocations.
    struct Search {
        std::vector<std::uint32_t> seen, before;
        std::vector<float> cost;
        std::vector<std::uint8_t> done;
        std::uint32_t round = 0;
        std::vector<std::pair<float, std::uint32_t>> open;
    };
    mutable Search search_;
};

/// People on foot: citizens on their way to a place, and passers-by who stroll
/// along the pavements.
class Pedestrians {
public:
    static constexpr std::uint32_t kStroller = 0xFFFFFFFF;
    struct Model {
        std::uint16_t kind = 0;
        float speed = 1.4f;        ///< m/s
        float cycleSeconds = 1.1f; ///< of the walk animation at that speed
        std::uint16_t frames = 1;
        /// Per era, a bit for each kind of citizen it stands for.
        std::array<std::uint8_t, 4> citizens{0x7F, 0x7F, 0x7F, 0x7F};
        /// The kinds it stands for in the eras of a model mask.
        unsigned users(unsigned mask) const {
            unsigned kinds = 0;
            for (unsigned era = 0; era < citizens.size(); ++era) kinds |= mask >> era & 1u ? citizens[era] : 0u;
            return kinds;
        }
    };
    struct Person {
        std::uint16_t model = 0;
        int x = 0, z = 0;     ///< cell being walked to
        int dx = 0, dz = 1;   ///< step that led there
        Vec3 position;
        float yaw = 0, phase = 0, side = 0;
        std::uint32_t citizen = kStroller;
        std::vector<std::uint32_t> path; ///< cells still to reach, last first
        float waited = 0;                ///< seconds at the kerb
        float age = 0;                   ///< seconds since setting out
        std::uint32_t serial = 0;        ///< the same as long as the walk lasts
    };

    Pedestrians(Pavements pavements, std::vector<Model> models, std::vector<float> cellWeights, std::uint64_t seed);
    /// The eras of the people who set out from now on.
    void setModelMask(unsigned mask) { modelMask_ = mask; }
    /// Number of passers-by without a destination.
    void setStrollers(std::size_t count);
    /// Sends a citizen from one building to another. False without a way.
    bool depart(std::uint32_t citizen, std::uint8_t kind, Vec3 from, Vec3 to);
    /// `danger` tells if a car is about to pass a point.
    void step(float seconds, const std::function<bool(Vec3)>& danger = {});
    std::vector<std::uint32_t> takeArrivals() { return std::exchange(arrivals_, {}); }
    /// Citizens are there at once after `seconds` on foot (realistic time); never by default.
    void setLongest(float seconds) { longest_ = seconds; }

    const std::vector<Person>& people() const { return people_; }
    const std::vector<Model>& models() const { return models_; }
    const Pavements& pavements() const { return pavements_; }
    Agent agent(const Person& person) const; ///< at height 0
    /// Walking speed of a citizen's model, m/s.
    float speedOf(std::uint32_t citizen, std::uint8_t kind) const {
        const int m = modelOf(citizen, kind);
        return m < 0 ? 1.4f : models_[static_cast<std::size_t>(m)].speed;
    }
    /// What this citizen looks like, as an index into the simulation's kinds, or -1.
    int kindOf(std::uint32_t citizen, std::uint8_t kind) const {
        const int m = modelOf(citizen, kind);
        return m < 0 ? -1 : models_[static_cast<std::size_t>(m)].kind;
    }
    /// A citizen who waits somewhere, with the looks they have when walking.
    Agent standing(std::uint32_t citizen, std::uint8_t kind, Vec3 position, float yaw) const;

private:
    /// Model of a citizen, always the same one; -1 without any.
    int modelOf(std::uint32_t citizen, std::uint8_t kind) const;
    void choose(Person& p);
    Vec3 goal(const Person& p) const;

    Pavements pavements_;
    std::vector<Model> models_;
    std::vector<std::uint32_t> cells_;
    std::vector<float> cumulative_;
    std::vector<Person> people_;
    std::size_t strollers_ = 0;
    std::uint32_t serial_ = 0;
    float longest_ = 1e30f;
    unsigned modelMask_ = ~0u;
    std::vector<std::uint32_t> arrivals_;
    Random random_;
};

} // namespace ocim
