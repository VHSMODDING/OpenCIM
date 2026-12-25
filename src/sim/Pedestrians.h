// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedWalker.h"
#include "game/City.h"
#include "sim/Agent.h"
#include "sim/RoadNetwork.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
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
    /// For each cell that can be crossed, the number of the area it belongs
    /// to (cells joined side by side); 0 where nobody walks. Two cells of
    /// different areas have no way between them.
    std::vector<std::uint32_t> area;
    /// No way joins these cells (unknown without `area`).
    bool apart(std::uint32_t a, std::uint32_t b) const { return !area.empty() && area[a] != area[b]; }

    static Pavements build(const City& city, const RoadNetwork& network);
    /// Works out `area` from `cost` (build() does it).
    void findAreas();
    bool at(int x, int z) const {
        return x >= 0 && z >= 0 && x < static_cast<int>(width) && z < static_cast<int>(depth) && walkable[static_cast<std::size_t>(z) * width + static_cast<std::size_t>(x)];
    }
    /// Cheapest way between two cells, start excluded; empty if there is none
    /// within a reasonable detour.
    std::vector<std::uint32_t> path(std::uint32_t from, std::uint32_t to) const { return path(from, to, search_); }
    /// Closest cell off the roadway, at most `reach` cells away.
    std::int64_t closest(Vec3 point, int reach) const;

    /// What a search keeps between calls, so that long walks cost no allocations.
    struct Search {
        struct Cell {
            std::uint32_t mark = 0;   ///< twice the search's number, plus one when done with
            std::uint32_t before = 0; ///< the cell it is reached from
            float cost = 0;           ///< spent to reach it
        };
        std::vector<Cell> cells;
        std::uint32_t round = 0;
        std::vector<std::vector<std::uint32_t>> buckets;
    };
    /// The same with a search of one's own, so that several can be made at once.
    std::vector<std::uint32_t> path(std::uint32_t from, std::uint32_t to, Search& search) const;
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
        std::uint16_t idleKind = 0, idleFrames = 0;
        float idleSeconds = 1;
        /// The kinds it stands for in the eras of a model mask.
        unsigned users(unsigned mask) const {
            unsigned kinds = 0;
            for (unsigned era = 0; era < citizens.size(); ++era) kinds |= mask >> era & 1u ? citizens[era] : 0u;
            return kinds;
        }
    };
    using Person=PedestrianMotion;

    Pedestrians(Pavements pavements, std::vector<Model> models, std::vector<float> cellWeights, std::uint64_t seed);
    ~Pedestrians();
    /// The eras of the people who set out from now on.
    void setModelMask(unsigned mask) { modelMask_ = mask; }
    void setNativeModels(std::vector<int> models) { nativeModels_ = std::move(models); }
    /// Number of passers-by without a destination.
    void setStrollers(std::size_t count);
    /// Sends a citizen from one building to another. False without a way.
    bool depart(std::uint32_t citizen, std::uint8_t kind, Vec3 from, Vec3 to);
    /// The same for a walk whose citizen may as well be there at once when
    /// there is no way: the way is looked for beside the simulation, on the
    /// other cores, and the walk starts at the next step(); without a way the
    /// citizen is among the arrivals then. False when it is plain already
    /// that there is none.
    bool departSoon(std::uint32_t citizen, std::uint8_t kind, Vec3 from, Vec3 to);
    /// `danger` tells if a car is about to pass a point.
    void step(float seconds, const std::function<bool(Vec3)>& danger = {});
    std::vector<std::uint32_t> takeArrivals() { return std::exchange(arrivals_, {}); }

    const std::vector<Person>& people() const { return people_; }
    std::vector<std::pair<Person,std::uint8_t>> saveWalks() const;
    bool restoreStroller(const Person& person);
    bool resumeNativeWalk(std::uint32_t citizen, std::uint16_t model, Vec3 position, float yaw, Vec3 destination,
                          const std::vector<Vec3>& route = {});
    bool resumeNativeStroller(std::uint16_t model, Vec3 position, float yaw, const std::vector<Vec3>& route = {});
    void resetNativeTraffic();
    std::uint64_t randomState() const { return random_.state(); }
    void restoreRandomState(std::uint64_t state) { random_.restoreState(state); }
    bool restoreWalk(const Person& person,std::uint8_t phase,bool apply=true);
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
    Agent standing(std::uint32_t citizen, std::uint8_t kind, Vec3 position, float yaw, double seconds = 0) const;
    void setIdle(std::uint16_t walkKind, std::uint16_t idleKind, std::uint16_t frames, float seconds);
    /// The same citizen walking, `walked` metres since setting out: the pose
    /// of the walk at that point of its cycle.
    Agent walking(std::uint32_t citizen, std::uint8_t kind, Vec3 position, float yaw, float walked) const;

private:
    /// Model of a citizen, always the same one; -1 without any.
    int modelOf(std::uint32_t citizen, std::uint8_t kind) const;
    void choose(Person& p);
    Vec3 goal(const Person& p) const;
    /// A walk ready to go but for its way: model, start and the like.
    bool prepare(std::uint32_t citizen, std::uint8_t kind, Vec3 from, Vec3 to, Person& p, std::uint32_t& start, std::uint32_t& end);
    /// The walks of departSoon() set out, in the order they were asked for.
    void settle();

    struct Workers; ///< threads that look for ways
    struct Soon {
        Person person;
        std::uint32_t start = 0, end = 0;
        std::vector<std::uint32_t> path;
    };
    Pavements pavements_;
    std::vector<Model> models_;
    std::vector<int> nativeModels_;
    std::vector<std::unique_ptr<Soon>> soon_;
    // Join workers before their pending jobs and pavement graph are freed.
    std::unique_ptr<Workers> workers_;
    std::vector<std::uint32_t> cells_;
    std::vector<float> cumulative_;
    std::vector<Person> people_;
    std::vector<std::uint8_t> reached_; ///< by person, in a step: at the point walked to
    std::size_t strollers_ = 0;
    std::uint32_t serial_ = 0;
    unsigned modelMask_ = ~0u;
    std::vector<std::uint32_t> arrivals_;
    Random random_;
};

} // namespace ocim
