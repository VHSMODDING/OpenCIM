// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/CitizenSchedule.h"
#include "formats/SavedPassenger.h"
#include "formats/CitizenIdentity.h"
#include "game/City.h"
#include "game/Calendar.h"
#include "game/CitizenRules.h"
#include "sim/Agent.h"
#include "sim/Pedestrians.h"
#include "sim/RoadNetwork.h"
#include "sim/Traffic.h"
#include "sim/Transit.h"

#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ocim {

/// A place where a car can be left: the p-* lanes of the parking tiles.
struct ParkingSpot {
    Vec3 position;
    float yaw = 0;
    bool taken = false;
    std::uint32_t nativeReference = 0;
};

/// Everyone who lives in the city. A citizen has a home, perhaps a job and a
/// car, and a plan: places to visit one after the other before going home.
///
/// Homes, jobs, cars and duties come from the game's scripts. The plans, the
/// choice of a place and the limit between walking and driving reproduce what
/// its saved games store; docs/formats/grid.md has the measurements.
class Citizens {
public:
    std::uint64_t randomState() const { return random_.state(); }
    void restoreRandomState(std::uint64_t state) { random_.restoreState(state); }
    /// What the traffic model knows as `model`, and who uses it.
    struct Choice {
        int model = -1; ///< -1: no car
        float weight = 1;
        Visit duty = Visit::None; ///< set for lorries, deliveries and emergencies
        int citizen = 0;
        unsigned eras = ~0u; ///< bits of the model mask it is for
        std::uint32_t nativeIndex = 0xffffffffu; ///< original generic choice in script order
    };
    /// Riding: waiting at a stop, or aboard.
    enum class State : std::uint8_t { Idle, Walking, Driving, ToStop, Riding, FromStop, ToCar, FromCar };
    using Tint = std::function<Vec3(std::uint16_t model, std::uint32_t id)>;

    /// Longest walk shown, in a straight line (FUN_100d18f0). Further away a
    /// citizen who goes on foot is there at once.
    static constexpr float kWalk = 250;
    /// Seconds on foot below which nobody takes the car.
    static constexpr float kCarFrom = 100;
    /// Longest walk shown; kWalk unless the realistic city option asks for more.
    void setWalkShown(float metres) { walkShown_ = metres; }

    Citizens(const City& city, const CitizenRules& rules, const RoadNetwork& network, std::vector<ParkingSpot> parking, std::vector<Choice> choices,
             std::size_t count, Tint tint, std::uint64_t seed, unsigned modelMask = ~0u);

    /// What the scripts set as the economy goes: percent of the citizens who lose
    /// their job at each plan, chances of the reasons, weight of prices.
    void setJoblessRate(int percent) { joblessRate_ = static_cast<std::uint32_t>(std::clamp(percent, 0, 100)); }
    CitizenRules& rules() { return rules_; }
    const CitizenRules& rules() const { return rules_; }

    /// The eras whose cars are in use (`modelMask` of the scripts). Who owns
    /// another car changes it little by little.
    void setModelMask(unsigned mask) { modelMask_ = mask; }

    /// Number of car owners that use their car.
    void setDrivers(std::size_t count, bool assignParking = true);
    /// economy.script: the weight of prices follows the economy.
    void setPriceMultiplier(float m) { priceMultiplier_ = m; }
    void step(float seconds, Traffic& traffic, Pedestrians& pedestrians, Transit& transit);
    /// The end of a step: those who set out by car in it take their way.
    void finishLeaving(Traffic& traffic, Pedestrians& pedestrians, Transit& transit);

    /// The game's date (days as it counts them), for the opening times of
    /// buildings (Places::open). `dayLength` is the seconds a day lasts: 8.64
    /// at the original's normal speed.
    void setDate(long date, float dayLength = 8.64f) {
        date_ = date;
        dayLength_ = dayLength;
    }
    /// Realistic time (sandbox option): the hour of the day and what kind of
    /// day it is. The citizens then go to work, school, the shops and out at
    /// the hours people do (docs/formats/grid.md, "Realistic time"). Without
    /// a call, or after `clearClock()`, they follow the original's cycle.
    void setClock(float hour, const DayInfo& day);
    void clearClock();
    bool realisticTime() const { return realistic_; }
    long gameDate() const { return date_; }
    float dayLength() const { return dayLength_; }
    void restoreClock(float hour, const DayInfo& day) { realistic_=true; hour_=hour; day_=day; }
    /// Seconds of play that many hours of the day last (realistic time).
    float secondsOf(float hours) const { return hoursFrom(hours); }

    /// A building was demolished. Its inhabitants move to other homes and its
    /// workers look for another job (*assumed*: what the engine does with them
    /// was not read); who is on the way there still goes.
    void removeBuilding(std::uint32_t placement);
    /// The stop of some journeys is now another place of the network.
    void moveStop(std::uint32_t from, std::uint32_t to) {
        for (auto& [citizen, journey] : journeys_) journey.moveStop(from, to);
    }

    /// setClusterData of the scenarios: a value for each cell of the map, z * width + x.
    /// Citizens then only work and visit where the value is that of their home.
    void setClusters(std::vector<std::uint8_t> clusters);

    std::size_t count() const { return citizens_.size(); }
    std::size_t owners() const { return owners_; }
    std::size_t drivers() const { return drivers_; }
    std::size_t parked() const { return parked_; }
    /// Trips ended since the start, by what they were for.
    std::size_t tripsOnFoot() const { return walked_; }
    std::size_t tripsByCar() const { return driven_; }
    std::size_t tripsByLine() const { return ridden_; }
    /// What the citizens of each kind chose since resetTrips(), counted when
    /// they set out, as FUN_100d18f0 does: on foot, by car, by line; those a
    /// line could have taken, and those only its tickets kept away.
    struct Trips {
        std::array<std::size_t, kCitizenKinds> walk{}, drive{}, travel{}, canTravel{}, priceTooHigh{};
    };
    const Trips& trips() const { return trips_; }
    void resetTrips() { trips_ = {}; }
    /// Citizens of a kind, and those of them without a job.
    std::size_t countOf(std::size_t kind) const;
    std::size_t joblessOf(std::size_t kind) const;
    /// Times that someone did not want to wait for a vehicle any longer.
    std::size_t deserted() const { return deserted_; }
    void appendParked(const Traffic& traffic, std::vector<Agent>& out) const;

    /// What the game's scripts ask about a citizen. Places are indices into the
    /// city's placements, or kNowhere.
    static constexpr std::uint32_t kNowhere = 0xFFFFFFFF;
    struct Info {
        std::uint8_t kind = 0;
        State state = State::Idle;
        int car = -1; ///< model in Traffic
        std::uint32_t home = kNowhere, work = kNowhere, start = kNowhere, target = kNowhere;
        bool angry = false; ///< walking away from a stop after waiting too long
    };
    Info info(std::uint32_t citizen) const;
    std::uint32_t identifier(std::uint32_t citizen) const {
        const auto id = citizens_.at(citizen).identifier;
        return id == kNone ? CitizenIdentity::generatedId(citizen) : id;
    }
    std::uint32_t characterChoice(std::uint32_t citizen) const { return citizens_.at(citizen).characterChoice; }
    std::optional<CitizenRide> saveRide(std::uint32_t citizen,bool walking=false, bool driving=false) const;
    std::optional<CitizenRide> saveDriving(std::uint32_t citizen) const;
    bool restoreDriving(const CitizenRide& ride, int model, int ownedModel, bool apply=true);
    bool restoreNativeParking(std::uint32_t citizen, int model, std::uint32_t reference);
    std::optional<Vec3> parkingPosition(std::uint32_t citizen) const;
    int drivingModel(std::uint32_t citizen) const { return citizens_.at(citizen).vehicle; }
    bool restoreRide(const CitizenRide& ride, bool apply=true, bool preserveParking=false);
    std::optional<SavedWalker> saveWalking(std::uint32_t citizen) const;
    bool restoreWalking(const SavedWalker& walker,bool apply=true);
    std::vector<CitizenSchedule> saveSchedules(const std::function<std::string(int)>& modelName) const;
    bool restoreSchedules(const std::vector<CitizenSchedule>& schedules, std::size_t driverCount,
                          const std::function<int(const std::string&)>& modelIndex);
    std::vector<CitizenIdentity> saveIdentities() const;
    bool restoreIdentities(const std::vector<CitizenIdentity>& identities);
    bool restoreNativeCitizens(const std::vector<GridMap::NativeCitizen>& citizens, bool restoreOwnership = true);
    void resetNativeTraffic(bool redrawOwnership = false);
    static std::optional<CitizenRide> nativeTrip(std::uint32_t id, const GridMap::NativeCitizen& record);
    /// Someone who reached the way into a metro station on foot (`at`, an
    /// entrance) and goes down to the platform, since the last call.
    struct Descent { std::uint32_t citizen = 0; std::uint8_t kind = 0; Vec3 at; };
    std::vector<Descent> takeDescents() { return std::exchange(descents_, {}); }
    /// How much the people of a building, by its index in the city's
    /// placements, take the lines: 0 to 15 (FUN_100d18f0), 0 if nobody lives there.
    unsigned popularity(std::uint32_t placement) const;
    /// Ordinary road segment beside a building, or RoadNetwork::kNone.
    std::uint32_t roadAccess(std::uint32_t placement) const;
    void refreshRoadAccess(const RoadNetwork& network);
    /// Trips by line ended since the last call, and the kinds of line taken, a bit each.
    struct Ride { std::uint32_t citizen = 0, start = kNowhere, target = kNowhere; std::uint8_t used = 0; };
    std::vector<Ride> takeRides() { return std::exchange(rides_, {}); }

private:
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;
    float walkShown_ = kWalk;
    /// Ways found for drivers who could not get onto the road yet.
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> waitingRoutes_;
    /// A step of a plan: home, work, or a visit.
    enum class Stop : std::uint8_t { Home, Work, Shopping, Leisure, Government, Duty };
    static constexpr std::size_t kMaxPlan = 8;

    struct Building {
        std::uint32_t segment = kNone; ///< lane where its visitors stop
        float kerb = 0;                ///< metres to that lane
        Vec3 position;
        std::uint32_t placement = kNowhere; ///< in the city
        std::array<Places::Duty, kCitizenKinds> duties;
        std::array<std::uint16_t, kCitizenKinds> works, homes;
        bool timelineAdded = false;
        std::uint8_t barred = 0; ///< kinds that never visit it
        std::uint32_t cell = 0;  ///< z * width + x of its item
        std::uint16_t open = 0, period = 0; ///< Places::open
        std::uint32_t phase = 0; ///< x + z of its item: where its opening times start
        /// Trips from there by line and otherwise since popularity was last set (FUN_100d18f0).
        std::uint8_t lineTrips = 0, otherTrips = 0, popularity = 0;
    };
    /// Buildings to draw from, by number of places.
    struct Pool {
        std::vector<std::uint32_t> buildings;
        std::vector<float> cumulative;
        void add(std::uint32_t building, float places);
        float total() const { return cumulative.empty() ? 0 : cumulative.back(); }
        std::uint32_t pick(Random& random) const;
    };
    struct Citizen {
        std::uint32_t home = kNone, work = kNone, place = kNone, target = kNone, spot = kNone;
        std::uint32_t identifier = kNone;
        std::uint32_t characterChoice = kNone;
        float timer = 0;          ///< seconds until the next departure is allowed
        float eagerness = 0;      ///< uses the car if below the share of drivers
        std::int16_t car = -1;    ///< own car
        std::int16_t vehicle = -1; ///< car in use, or parked at `spot`
        std::uint8_t kind = 0, planned = 0, tries = 0;
        Stop going = Stop::Home; ///< realistic time: what the trip under way is for
        Visit duty = Visit::None;
        State state = State::Idle;
        bool angry = false; ///< walking away from a stop after waiting too long
        std::array<Stop, kMaxPlan> plan{}; ///< next stop last
    };

    /// Draws a vehicle for a duty, or an own car (None): a model, -1 for no car.
    std::int16_t drawVehicle(const Citizen& c, Visit duty);
    /// Draws a building by its places, favouring those close to home.
    std::uint32_t nearHome(const Pool& pool, std::uint32_t home, std::uint8_t kind, Visit visit = Visit::None);
    /// The building takes visitors of that kind today (Places::open).
    bool opened(const Building& b, Visit visit) const;
    /// Realistic time: whether the next stop may be set out for now; if not,
    /// the timer is set to when it may, or the stop is given up.
    bool onTime(std::uint32_t id, Citizen& c);
    /// Realistic time: how long a citizen stays where the trip led, seconds.
    float stay(std::uint32_t id, const Citizen& c);
    /// Realistic time: hours of the day a trip from where the citizen is to a building takes, about.
    float tripHours(const Citizen& c, std::uint32_t target) const;
    /// Realistic time: the plan of the day.
    void planDay(std::uint32_t id, Citizen& c);
    float hoursFrom(float hours) const { return hours * dayLength_ / 24; }
    /// A trip set out from a building, by line or not.
    void countTrip(std::uint32_t building, bool byLine);
    bool closeEnough(std::uint32_t home, std::uint32_t place);
    std::uint8_t cluster(const Building& b) const { return b.cell < clusters_.size() ? clusters_[b.cell] : 0; }
    void findWork(Citizen& c);
    void dismiss(Citizen& c);
    void populateTimelineHomes();
    void makePlan(Citizen& c);
    std::uint32_t destination(const Citizen& c, Stop stop);
    /// A citizen setting out, between deciding where and taking a way: the
    /// car's way is looked for with those of the others setting out in the
    /// same step, on all the cores.
    struct Trip {
        std::uint32_t id = 0;
        Stop stop = Stop::Home;
        float cycle = 0, speed = 1, walk = 0;
        bool close = false;
        bool own = false;   ///< with the citizen's own car, or on foot or by line
        bool able = false;  ///< with a vehicle of the employer
        bool byCar = false; ///< the car is weighed: `route` is its way
        bool routed = false; ///< `route` is known; else it is looked for from `seed`
        std::uint32_t seed = 0;
        std::vector<std::uint32_t> route;
    };
    /// Up to the car's way; nothing when the citizen does not set out now.
    std::optional<Trip> leave(std::uint32_t id, Traffic& traffic, Pedestrians& pedestrians);
    /// The rest, once the way is known.
    void setOut(Trip& trip, Traffic& traffic, Pedestrians& pedestrians, Transit& transit);
    void skipStop(Citizen& c);
    /// Sets out for a stop, if a line goes to the target.
    bool ride(std::uint32_t id, const Transit::Journey& journey, Pedestrians& pedestrians, Transit& transit);
    void arrive(Citizen& c);
    void endRide(std::uint32_t id);
    void park(Citizen& c);
    void unpark(Citizen& c);

    CitizenRules rules_;
    std::array<std::vector<std::uint32_t>, kCitizenKinds> freeWork_; ///< buildings with a place, once per place
    float cellSize_ = 3;
    std::uint32_t joblessRate_ = 2; ///< economy.script with a fair economy
    Tint tint_;
    std::vector<Building> buildings_;
    std::vector<std::uint8_t> clusters_;
    std::unordered_map<std::uint32_t, std::uint32_t> byPlacement_; ///< building of a placement
    std::array<Pool, kVisitKinds> visits_;
    std::vector<ParkingSpot> parking_;
    std::vector<Choice> choices_;
    std::vector<Citizen> citizens_;
    std::size_t owners_ = 0, drivers_ = 0, parked_ = 0, walked_ = 0, driven_ = 0, ridden_ = 0, deserted_ = 0;
    std::unordered_map<std::uint32_t, Transit::Journey> journeys_; ///< of those in state ToStop
    std::unordered_map<std::uint32_t, Vec3> stopPoints_;           ///< where they walk to, for those in state ToStop
    std::vector<Descent> descents_;
    std::unordered_map<std::uint32_t, std::uint8_t> used_; ///< kinds of line, of those in state FromStop
    std::vector<Ride> rides_;
    Trips trips_;
    std::vector<Trip> leaving_; ///< setting out by car at the end of this step
    Traffic::WayBatch carWays_; ///< their ways
    unsigned modelMask_ = ~0u;
    float share_ = 1;
    float priceMultiplier_ = 1;
    long date_ = 0;
    float dayLength_ = 8.64f;
    bool realistic_ = false;
    float hour_ = 8.5f;
    DayInfo day_;
    Random random_;
};

} // namespace ocim
