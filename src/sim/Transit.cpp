// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Transit.h"

#include "sim/Company.h"

#include <algorithm>
#include <cmath>

namespace ocim {
namespace {

constexpr float kCruise = 10;         // m/s between two stops, for estimates only
constexpr float kPerStop = 8;         // seconds lost at a stop, idem
constexpr float kGone = 20;           // seconds an angry face stays at the stop (assumed)

bool serves(const Transit::Line& line, std::uint32_t stop) { return std::find(line.stops.begin(), line.stops.end(), stop) != line.stops.end(); }

bool shuttleOccupied(const std::vector<Transit::Line>& lines, const Transit::Line& line) {
    if (line.shuttleSection == Transit::kNone) return false;
    for (const auto& other : lines)
        if (other.shuttleSection == line.shuttleSection)
            for (const auto& vehicle : other.vehicles)
                if (vehicle.car != Transit::kNone) return true;
    return false;
}

} // namespace

Transit::Transit(const RoadNetwork& network, std::vector<VehicleType> types, std::uint64_t seed)
    : network_(network), types_(std::move(types)), stops_(network.stopSites().size()), random_(seed ^ 0xB005ull) {}

const Transit::Line* Transit::line(std::uint32_t id) const {
    const auto it = std::find_if(lines_.begin(), lines_.end(), [&](const Line& l) { return l.id == id; });
    return it == lines_.end() ? nullptr : &*it;
}

Transit::Line* Transit::find(std::uint32_t id) { return const_cast<Line*>(line(id)); }

Transit::Stats Transit::stats() const {
    Stats s;
    s.lines = lines_.size();
    double waited = 0;
    for (const Line& l : lines_) {
        s.vehicles += l.vehicles.size();
        s.carried += l.carried;
        waited += l.waited;
        for (const Vehicle& v : l.vehicles) s.aboard += v.aboard.size();
    }
    for (const Stop& stop : stops_) s.waiting += stop.queue.size();
    if (s.carried) s.meanWait = static_cast<float>(waited / static_cast<double>(s.carried));
    return s;
}

std::uint32_t Transit::nearestSite(Vec3 point, float reach, int way) const {
    std::uint32_t best = kNone;
    if (reach <= 0) return best;
    float nearestSquared = reach * reach;
    for (std::uint32_t i = 0; i < stops_.size(); ++i) {
        const auto& site = sites()[i];
        if (site.way != way || site.removed) continue;
        const float dx = site.position.x - point.x, dz = site.position.z - point.z;
        const float squared = dx * dx + dz * dz;
        if (squared < nearestSquared) {
            nearestSquared = squared;
            best = i;
        }
    }
    return best;
}

void Transit::buildStop(std::uint32_t stop, std::uint8_t look, bool original, float attractiveness) {
    if (stop >= stops_.size() || stops_[stop].built) return;
    stops_[stop].built = true;
    stops_[stop].attractiveness = attractiveness;
    stops_[stop].look = look;
    stops_[stop].original = original;
}

void Transit::changeLook(std::uint32_t stop, std::uint8_t look, float attractiveness) {
    stops_[stop].look = look;
    stops_[stop].original = false;
    stops_[stop].attractiveness = attractiveness;
    stops_[stop].todaysAttractiveness.reset();
}

bool Transit::used(std::uint32_t stop) const {
    return std::any_of(lines_.begin(), lines_.end(), [&](const Line& l) { return serves(l, stop); });
}

bool Transit::removeStop(std::uint32_t stop, bool original) {
    if (stop >= stops_.size() || !stops_[stop].built || (stops_[stop].original && !original) || used(stop)) return false;
    for (const Stop::Waiting& w : stops_[stop].queue) deserters_.push_back(w.citizen);
    stops_[stop] = {};
    return true;
}

void Transit::moveStop(std::uint32_t from, std::uint32_t to) {
    if (from == to || from >= stops_.size() || to >= stops_.size()) return;
    stops_[to] = std::exchange(stops_[from], {});
    const auto move = [&](std::uint32_t& stop) {
        if (stop == from) stop = to;
    };
    const auto moveVehicle = [&](Vehicle& v) {
        move(v.stop);
        for (Passenger& p : v.aboard) {
            move(p.to);
            p.rest.moveStop(from, to);
        }
    };
    for (Line& l : lines_) {
        for (std::uint32_t& s : l.stops) move(s);
        if (auto use = l.use.extract(from)) {
            use.key() = to;
            l.use.insert(std::move(use));
        }
        for (Vehicle& v : l.vehicles) moveVehicle(v);
    }
    for (Stop& s : stops_)
        for (Stop::Waiting& w : s.queue) {
            move(w.to);
            w.rest.moveStop(from, to);
        }
    for (Arrival& a : arrivals_) {
        move(a.stop);
        a.next.moveStop(from, to);
    }
}

void Transit::leaveRemoved(Traffic& traffic) {
    const auto gone = [&](const std::vector<std::uint32_t>& way) {
        return std::any_of(way.begin(), way.end(), [&](std::uint32_t s) { return network_.lanes()[network_.segments()[s].lane].removed; });
    };
    for (Line& l : lines_)
        for (Vehicle& v : l.vehicles)
            if (const Traffic::Car* car = traffic.find(v.car); v.car != kNone && (!car || gone(car->route))) {
                if (car) traffic.remove(v.car);
                v.car = kNone;
                v.standing = false;
            }
}

std::uint32_t Transit::createLine(int transport, bool closed) {
    Line line;
    line.id = nextLine_++;
    line.closed = closed;
    line.transport = transport;
    lines_.push_back(std::move(line));
    return lines_.back().id;
}

void Transit::removeLine(std::uint32_t id, Traffic& traffic) {
    Line* l = find(id);
    if (!l) return;
    // The company keeps the vehicles: they go to the depot, even past its places (linepanel.script, deleteLine).
    for (Vehicle& v : l->vehicles) {
        withdraw(v, traffic);
        v.broken = 0;
        v.stop = kNone;
        v.earned = 0;
        depot_.push_back(std::move(v));
    }
    l->vehicles.clear();
    l->stops.clear();
    disappoint(*l);
    std::erase_if(lines_, [&](const Line& other) { return other.id == id; });
}

void Transit::rerouted() {
    stops_.resize(network_.stopSites().size());
    for (Line& l : lines_) updateHops(l);
}

bool Transit::addStop(std::uint32_t id, std::uint32_t stop) {
    Line* l = find(id);
    if (!l || stop >= stops_.size() || !stops_[stop].built || sites()[stop].removed) return false;
    if (serves(*l, stop) || sites()[stop].way != l->transport) return false;
    l->stops.push_back(stop);
    updateHops(*l);
    return true;
}

bool Transit::extend(std::uint32_t id, std::uint32_t stop) {
    Line* l = find(id);
    if (!l || stop >= stops_.size() || !stops_[stop].built || sites()[stop].removed || sites()[stop].way != l->transport) return false;
    if (!l->closed) {
        if (l->stops.size() > 1 && l->stops.front() == stop) {
            l->closed = true;
            updateHops(*l);
            return true;
        }
        return addStop(id, stop);
    }
    if (l->stops.empty()) return addStop(id, stop);
    if (serves(*l, stop)) return false;
    // On a closed line: between the two stops where it costs the least.
    Line best;
    float least = 0;
    for (std::size_t i = 1; i <= l->stops.size(); ++i) {
        Line trial;
        trial.stops = l->stops;
        trial.stops.insert(trial.stops.begin() + static_cast<std::ptrdiff_t>(i), stop);
        updateHops(trial);
        if (trial.hops[i - 1].route.empty() || trial.hops[i].route.empty()) continue;
        const float detour = trial.hops[i - 1].length + trial.hops[i].length - (i - 1 < l->hops.size() ? l->hops[i - 1].length : 0.0f);
        if (best.stops.empty() || detour < least) {
            least = detour;
            best = std::move(trial);
        }
    }
    if (best.stops.empty()) return false;
    l->stops = std::move(best.stops);
    l->hops = std::move(best.hops);
    l->shuttleSection = best.shuttleSection;
    return true;
}

void Transit::shorten(std::uint32_t id, std::size_t index) {
    Line* l = find(id);
    if (!l || index >= l->stops.size()) return;
    if (index == 0 && l->closed) {
        l->closed = false;
        disappoint(*l);
        return;
    }
    takeStopOff(id, index);
}

void Transit::swapStops(std::uint32_t id, std::size_t a, std::size_t b) {
    Line* l = find(id);
    if (!l || a >= l->stops.size() || b >= l->stops.size() || a == b) return;
    std::swap(l->stops[a], l->stops[b]);
    updateHops(*l);
    disappoint(*l);
}

void Transit::setTicket(std::uint32_t id, float cents) {
    if (Line* l = find(id)) l->ticket = cents;
}

void Transit::setStopAttractiveness(std::uint32_t stop, float value) {
    if (stop < stops_.size()) stops_[stop].todaysAttractiveness = value;
}

void Transit::setStopName(std::uint32_t stop, std::string name) {
    if (stop < stops_.size()) stops_[stop].name = std::move(name);
}

void Transit::setCondition(std::uint32_t id, std::size_t vehicle, float condition, std::optional<double> metres, std::optional<std::size_t> carried) {
    Line* l = find(id);
    if (!l || vehicle >= l->vehicles.size()) return;
    l->vehicles[vehicle].condition = condition;
    // The scripts give the distance kept with the company's records, that of
    // the last month's end: the month starts there.
    if (metres) l->vehicles[vehicle].metres = l->vehicles[vehicle].monthStart = *metres;
    if (carried) l->vehicles[vehicle].carried = *carried;
}

float Transit::ticket(const Line& line) const { return line.ticket ? *line.ticket : tickets_[static_cast<std::size_t>(std::clamp(line.transport, 0, 4))]; }

int Transit::mood(std::uint32_t stop) const {
    const Stop& s = stops_[stop];
    if (s.gone.size() > 1) return 3;
    int worst = 0;
    for (const Stop::Waiting& w : s.queue) worst = std::max(worst, w.mood());
    return worst;
}

std::size_t Transit::connectedStops(const Line& line, unsigned kinds) const {
    return static_cast<std::size_t>(std::count_if(line.stops.begin(), line.stops.end(), [&](std::uint32_t s) {
        return std::any_of(lines_.begin(), lines_.end(), [&](const Line& other) {
            if (other.id == line.id || !other.active || !other.serviceOpen || !(kinds >> other.transport & 1u)) return false;
            return std::any_of(other.stops.begin(), other.stops.end(), [&](std::uint32_t o) {
                return distance(sites()[s].position, sites()[o].position) <= std::max(catchment(sites()[s].way), catchment(sites()[o].way));
            });
        });
    }));
}

void Transit::takeStopOff(std::uint32_t id, std::size_t index) {
    Line* l = find(id);
    if (!l || index >= l->stops.size()) return;
    l->use.erase(l->stops[index]);
    l->stops.erase(l->stops.begin() + static_cast<std::ptrdiff_t>(index));
    updateHops(*l);
    disappoint(*l);
}

bool Transit::addVehicle(std::uint32_t id, std::uint16_t type, std::size_t at, float condition, double metres) {
    Line* l = find(id);
    if (!l || type >= types_.size() || types_[type].transport != l->transport) return false;
    Vehicle v;
    v.id = nextVehicle_++;
    v.type = type;
    v.condition = condition;
    v.metres = v.monthStart = metres;
    if (!l->stops.empty()) v.stop = l->stops[(at == kSpread ? spreadStart(*l) : at) % l->stops.size()];
    l->vehicles.push_back(std::move(v));
    return true;
}

std::size_t Transit::spreadStart(const Line& line) const {
    // The vehicles leave one after the other from the first stop in the
    // original; OpenCiM starts each new one where the line is the emptiest:
    // the stop whose distance along the line to the nearest vehicle (the
    // stop it goes to) is the largest, the hops' lengths making the distances.
    const std::size_t n = line.stops.size();
    if (n < 2 || line.vehicles.empty()) return 0;
    std::vector<double> along(n, 0);
    double total = 0;
    for (std::size_t k = 0; k < n; ++k) {
        along[k] = total;
        const float hop = k < line.hops.size() ? line.hops[k].length : 0;
        total += hop > 0 ? hop : 1;
    }
    std::vector<std::size_t> taken;
    for (const Vehicle& v : line.vehicles)
        if (const auto it = std::find(line.stops.begin(), line.stops.end(), v.stop); it != line.stops.end()) taken.push_back(static_cast<std::size_t>(it - line.stops.begin()));
    if (taken.empty()) return 0;
    std::size_t best = 0;
    double widest = -1;
    for (std::size_t k = 0; k < n; ++k) {
        double nearest = total;
        for (const std::size_t t : taken) {
            const double d = std::abs(along[k] - along[t]);
            nearest = std::min(nearest, std::min(d, total - d));
        }
        if (nearest > widest) {
            widest = nearest;
            best = k;
        }
    }
    return best;
}

bool Transit::restoreVehicleMotion(std::uint32_t id, std::size_t index, const VehicleMotion& state, Traffic& traffic) {
    Line* l=find(id);
    if (!l || index>=l->vehicles.size() || !l->active) return false;
    if (shuttleOccupied(lines_, *l)) return false;
    Vehicle& v=l->vehicles[index];
    const auto car=traffic.restoreMotion(types_[v.type].model,state);
    if (car==kNone) return false;
    v.car=car; v.standing=state.standing; v.finishingService=state.finishingService;
    v.failing=state.failing; v.timer=state.timer; v.exchange=state.exchange;
    v.stood=state.stood; v.broken=state.broken;
    return true;
}

bool Transit::restoreNativeVehicle(std::uint32_t id, std::size_t index, std::uint32_t stop, float timer,
                                   const std::optional<VehicleMotion>& motion, Traffic& traffic) {
    auto* line = find(id);
    if (!line || !line->active || index >= line->vehicles.size() || !serves(*line, stop)) return false;
    auto& vehicle = line->vehicles[index];
    if (motion && restoreVehicleMotion(id, index, *motion, traffic)) {
        vehicle.stop = stop;
        return true;
    }
    if (shuttleOccupied(lines_, *line)) return false;
    const auto& site = sites()[stop];
    const auto car = traffic.launch(types_[vehicle.type].model, site.segment, site.halt, {1, 1, 1});
    if (car == kNone) return false;
    vehicle.car = car; vehicle.stop = stop; vehicle.standing = true;
    vehicle.timer = std::max(timer, kStopTime);
    return true;
}

void Transit::resetNativeTraffic(Traffic& traffic, const std::vector<GridMap::SavedLine>& saved) {
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        auto& line = lines_[i];
        line.carried = line.changed = 0; line.waited = 0; line.use.clear(); line.ticket.reset();
        for (std::size_t j = 0; j < line.vehicles.size(); ++j) {
            auto& vehicle = line.vehicles[j];
            withdraw(vehicle, traffic);
            vehicle.carried = 0;
            if (i < saved.size() && j < saved[i].vehicles.size() && !line.stops.empty())
                vehicle.stop = line.stops[saved[i].vehicles[j].lastStop % line.stops.size()];
        }
    }
    for (auto& stop : stops_) stop.queue.clear();
    arrivals_.clear(); held_.clear(); deserters_.clear();
}

void Transit::restoreLineHistory(std::uint32_t id,bool closed,bool serviceOpen,std::optional<float> ticket,
                                 std::size_t carried,std::size_t changed,double waited,std::map<std::uint32_t,Line::Use> use) {
    if(auto* line=find(id)) {
        line->closed=closed; line->serviceOpen=serviceOpen; line->ticket=ticket;
        line->carried=carried; line->changed=changed; line->waited=waited; line->use=std::move(use);
        updateHops(*line);
    }
}

void Transit::restoreVehicleHistory(std::uint32_t id, std::size_t index, const VehicleHistory& history) {
    if (Line* l = find(id); l && index < l->vehicles.size())
        static_cast<VehicleHistory&>(l->vehicles[index]) = history;
}

void Transit::removeVehicle(std::uint32_t id, std::size_t index, Traffic& traffic) {
    Line* l = find(id);
    if (!l || index >= l->vehicles.size()) return;
    withdraw(l->vehicles[index], traffic);
    l->vehicles.erase(l->vehicles.begin() + static_cast<std::ptrdiff_t>(index));
    disappoint(*l);
}

std::pair<const Transit::Line*, std::size_t> Transit::locate(std::uint32_t vehicle) const {
    for (const Line& l : lines_)
        for (std::size_t i = 0; i < l.vehicles.size(); ++i)
            if (l.vehicles[i].id == vehicle) return {&l, i};
    return {nullptr, 0};
}

void Transit::setTransport(std::uint32_t id, int transport) {
    if (Line* l = find(id); l && l->stops.empty() && l->vehicles.empty()) l->transport = transport;
}

void Transit::restore(std::uint32_t id, std::vector<std::uint32_t> stops, bool closed) {
    Line* l = find(id);
    if (!l) return;
    l->stops = std::move(stops);
    l->closed = closed;
    updateHops(*l);
}

std::size_t Transit::inDepot(int transport) const {
    return static_cast<std::size_t>(std::count_if(depot_.begin(), depot_.end(), [&](const Vehicle& v) { return types_[v.type].transport == transport; }));
}

bool Transit::store(std::uint16_t type) {
    if (type >= types_.size() || inDepot(types_[type].transport) >= kDepotPlaces) return false;
    Vehicle v;
    v.id = nextVehicle_++;
    v.type = type;
    depot_.push_back(std::move(v));
    return true;
}

bool Transit::park(std::uint32_t id, std::size_t index, Traffic& traffic) {
    Line* l = find(id);
    if (!l || index >= l->vehicles.size() || inDepot(types_[l->vehicles[index].type].transport) >= kDepotPlaces) return false;
    Vehicle v = std::move(l->vehicles[index]);
    withdraw(v, traffic);
    v.broken = 0;
    v.earned = 0; // linepanel.script, deleteVehicle
    v.stop = kNone;
    depot_.push_back(std::move(v));
    l->vehicles.erase(l->vehicles.begin() + static_cast<std::ptrdiff_t>(index));
    disappoint(*l);
    return true;
}

bool Transit::dispatch(std::size_t index, std::uint32_t id) {
    Line* l = find(id);
    if (!l || l->stops.size() < 2 || index >= depot_.size() || types_[depot_[index].type].transport != l->transport) return false;
    Vehicle v = std::move(depot_[index]);
    depot_.erase(depot_.begin() + static_cast<std::ptrdiff_t>(index));
    v.stop = l->stops[spreadStart(*l)];
    l->vehicles.push_back(std::move(v));
    return true;
}

void Transit::removeFromDepot(std::size_t index) {
    if (index < depot_.size()) depot_.erase(depot_.begin() + static_cast<std::ptrdiff_t>(index));
}

bool Transit::serviceAt(int start, int end, float hour) {
    const float minute = (hour - 24 * std::floor(hour / 24)) * 60;
    return start == end || (start < end ? minute >= start && minute < end : minute >= start || minute < end);
}

void Transit::refreshService(Line& line) {
    const bool open = serviceAt(line.serviceStart, line.serviceEnd, serviceHour_);
    if (line.serviceOpen == open) return;
    line.serviceOpen = open;
    if (!open) {
        for (Vehicle& v : line.vehicles) v.finishingService = v.car != kNone;
        disappoint(line);
    }
}

void Transit::setServiceHours(std::uint32_t id, int start, int end) {
    if (start < 0 || start >= 1440 || end < 0 || end >= 1440) return;
    if (Line* l = find(id)) {
        l->serviceStart = start;
        l->serviceEnd = end;
        refreshService(*l);
    }
}

void Transit::setHour(float hour) {
    if (!std::isfinite(hour)) return;
    serviceHour_ = hour;
    for (Line& line : lines_) refreshService(line);
}

void Transit::setActive(std::uint32_t id, bool active, Traffic& traffic) {
    Line* l = find(id);
    if (!l || l->active == active) return;
    l->active = active;
    if (active) return;
    for (Vehicle& v : l->vehicles) withdraw(v, traffic);
    disappoint(*l);
}

void Transit::withdraw(Vehicle& v, Traffic& traffic) {
    // Passengers get off where the vehicle was heading: nobody is lost.
    for (const Passenger& p : v.aboard) arrivals_.push_back({p.citizen, v.stop, {}, p.paid, std::nullopt});
    v.aboard.clear();
    if (v.car != kNone) traffic.remove(v.car);
    v.car = kNone;
    v.standing = false;
    v.finishingService = false;
}

void Transit::disappoint(const Line& line) {
    const bool running = usable(line);
    for (std::uint32_t s = 0; s < stops_.size(); ++s)
        std::erase_if(stops_[s].queue, [&](const Stop::Waiting& w) {
            if (w.line != line.id || (running && serves(line, s) && serves(line, w.to))) return false;
            deserters_.push_back(w.citizen);
            return true;
        });
}

void Transit::updateHops(Line& line) {
    line.hops.assign(line.stops.size() > 1 ? line.stops.size() : 0, {});
    for (std::size_t i = 0; i < line.hops.size(); ++i) {
        Hop& hop = line.hops[i];
        // A metro platform is served from both sides: the shortest way counts.
        const auto ends = [&](std::uint32_t stop) {
            const RoadNetwork::StopSite& s = sites()[stop];
            std::vector<std::uint32_t> out{s.segment};
            if (s.alternative != RoadNetwork::kNone) out.push_back(s.alternative);
            return out;
        };
        float length = 0;
        for (const std::uint32_t from : ends(line.stops[i]))
            for (const std::uint32_t to : ends(line.stops[(i + 1) % line.stops.size()])) {
                std::vector<std::uint32_t> route = network_.route(from, to);
                float l = 0;
                for (const std::uint32_t s : route) l += network_.segments()[s].length;
                if (!route.empty() && (hop.route.empty() || l < length)) {
                    hop.route = std::move(route);
                    length = l;
                }
            }
        hop.seconds = length / kCruise + kPerStop;
        hop.length = length;
    }
    // A junction splits a reserved track into several sections. Trams
    // reversing on a shared arm can still block one another nose to nose,
    // even when a different arm of the same line has two tracks.
    line.shuttleSection = kNone;
    if (line.hops.empty() || std::any_of(line.hops.begin(), line.hops.end(), [](const Hop& h) { return h.route.empty(); })) return;
    const auto section = [&](std::uint32_t s) {
        return network_.lanes()[network_.segments()[s].lane].singleTrack;
    };
    // A tram can wait on a separate approach while the previous one
    // returns from the single-track terminus. Only a shuttle without
    // any passing place needs to alternate vehicles for the whole line.
    for (auto id : line.stops)
        if (section(sites()[id].segment) == kNone && sites()[id].alternative == kNone) return;
    auto arrival = line.hops.back().route.back();
    for (const Hop& hop : line.hops) {
        // At a two-sided stop the next hop can start on the opposite
        // segment without an explicit cab change in the route.
        const auto departure = hop.route.front();
        if (arrival != departure && section(arrival) == section(departure))
            line.shuttleSection = std::min(line.shuttleSection, section(departure));
        for (std::size_t i = 1; i < hop.route.size(); ++i)
            if (section(hop.route[i]) != kNone && network_.trackTurn(hop.route[i-1], hop.route[i]))
                line.shuttleSection = std::min(line.shuttleSection, section(hop.route[i]));
        arrival = hop.route.back();
    }
}

bool Transit::usable(const Line& line) const {
    return line.active && line.serviceOpen && line.closed && line.stops.size() > 1 && !line.vehicles.empty() &&
           std::none_of(line.hops.begin(), line.hops.end(), [](const Hop& h) { return h.route.empty(); });
}

float Transit::loop(const Line& line) const {
    float sum = 0;
    for (const Hop& h : line.hops) sum += h.seconds;
    return sum;
}

float Transit::attractiveness(std::uint32_t stop) const {
    if (stops_[stop].todaysAttractiveness) return *stops_[stop].todaysAttractiveness;
    const int way = sites()[stop].way;
    const float care = static_cast<float>(stopCare_[static_cast<std::size_t>(std::clamp(way, 0, 4))]);
    return stops_[stop].attractiveness * (1.167f - 0.2f / (care * 0.01f + 0.2f));
}

std::optional<Transit::Choice> Transit::plan(Vec3 from, Vec3 to, const Rider& rider, float limit, unsigned allowed) const {
    // FUN_1011a200: the cheapest path over the stops, in seconds. Random
    // factors are drawn as the path is searched; without a generator, the
    // middle of each range.
    constexpr float kNever = 1e30f;
    const auto draw = [&](float a, float b) { return rider.random ? rider.random->range(a, b) : (a + b) / 2; };
    const float pace = 1 / std::max(0.1f, rider.walkSpeed);
    std::optional<Choice> best;
    float least = limit;
    // Lines in service, their quality (the engine's value is unknown to the
    // scripts; the mean attractiveness of their vehicles is assumed) and their ticket.
    std::vector<const Line*> open;
    std::vector<float> quality, ticket;
    for (const Line& l : lines_)
        if (usable(l) && allowed >> l.transport & 1u) {
            open.push_back(&l);
            float q = 0;
            for (const Vehicle& v : l.vehicles) q += types_[v.type].attractiveness * v.condition;
            quality.push_back(q / static_cast<float>(l.vehicles.size()));
            ticket.push_back(std::max(1.0f, this->ticket(l) - 200) * rider.significance);
        }
    if (open.empty()) return best;
    // The stops that lines serve, numbered here.
    std::vector<std::uint32_t> served;
    for (const Line* l : open) served.insert(served.end(), l->stops.begin(), l->stops.end());
    std::sort(served.begin(), served.end());
    served.erase(std::unique(served.begin(), served.end()), served.end());
    const std::size_t n = served.size();
    const auto index = [&](std::uint32_t stop) { return static_cast<std::size_t>(std::lower_bound(served.begin(), served.end(), stop) - served.begin()); };
    std::vector<float> appeal(n);
    for (std::size_t i = 0; i < n; ++i) appeal[i] = attractiveness(served[i]);

    // By number of lines taken: the cost on reaching a stop to board, on getting off at a stop, and how.
    struct Ride {
        std::size_t line = 0;
        std::uint32_t from = kNone;
        std::size_t place = 0;  ///< where on the line one got off
        unsigned kinds = 0;     ///< kinds of transport paid for so far
    };
    std::array<std::vector<float>, kMaxLegs> ready, off;
    std::array<std::vector<Ride>, kMaxLegs> rides;
    std::array<std::vector<std::size_t>, kMaxLegs> walkedFrom; // stop got off at, before boarding here
    for (std::size_t k = 0; k < kMaxLegs; ++k) {
        ready[k].assign(n, kNever);
        off[k].assign(n, kNever);
        rides[k].assign(n, {});
        walkedFrom[k].assign(n, n);
    }
    // A stretch's random share over its time is drawn once for those who stay aboard.
    const auto stretch = [&](std::size_t line) { return draw(1, 2 - 0.8f * quality[line]); };
    std::vector<std::vector<float>> staying(open.size());
    for (std::size_t i = 0; i < open.size(); ++i)
        for (const Hop& hop : open[i]->hops) staying[i].push_back(stretch(i) * hop.seconds + 5);
    for (std::size_t s = 0; s < n; ++s)
        if (const float d = distance(sites()[served[s]].position, from); d <= catchment(sites()[served[s]].way))
            ready[0][s] = d * pace + draw(0, 1 - 0.8f * appeal[s]) * 6;

    for (std::size_t k = 0; k < kMaxLegs; ++k) {
        for (std::size_t i = 0; i < open.size(); ++i) {
            const Line& l = *open[i];
            const std::size_t count = l.stops.size();
            for (std::size_t a = 0; a < count; ++a) {
                const float start = ready[k][index(l.stops[a])];
                if (start >= least) continue;
                unsigned kinds = 0;
                if (k > 0) {
                    // Changes lead to every stretch leaving from close by, save the one
                    // that goes on from here (FUN_10119290): that is staying aboard.
                    const Ride& last = rides[k - 1][walkedFrom[k][index(l.stops[a])]];
                    if (last.line == i && last.place == a) continue;
                    kinds = last.kinds;
                }
                // The ticket counts once for each kind of transport.
                const unsigned kind = 1u << std::clamp(l.transport, 0, 4);
                float ride = start + (kinds & kind ? 0 : ticket[i]);
                for (std::size_t q = 1; q < count; ++q) {
                    // Each stretch at a random share over its time, 5 s more at each stop passed.
                    const std::size_t hop = (a + q - 1) % count;
                    ride += q > 1 ? staying[i][hop] : stretch(i) * l.hops[hop].seconds;
                    if (ride >= least) break; // it only gets dearer
                    const std::uint32_t stop = l.stops[(a + q) % count];
                    if (stop == l.stops[a]) continue;
                    const std::size_t t = index(stop);
                    if (ride < off[k][t]) {
                        off[k][t] = ride;
                        rides[k][t] = {i, l.stops[a], (a + q) % count, kinds | kind};
                    }
                }
            }
        }
        for (std::size_t t = 0; t < n; ++t) {
            if (off[k][t] >= least) continue;
            // The target within 50 cells along each axis of the last stop.
            const Vec3 stop = sites()[served[t]].position;
            if (std::abs(stop.x - to.x) > kWalkFromStop || std::abs(stop.z - to.z) > kWalkFromStop) continue;
            const float cost = off[k][t] + distance(stop, to) * pace;
            if (cost >= least) continue;
            least = cost;
            // Back from the last stop to the first.
            std::array<Leg, kMaxLegs> legs;
            std::size_t at = t;
            for (std::size_t j = k + 1; j-- > 0;) {
                const Ride& r = rides[j][at];
                legs[j] = {open[r.line]->id, r.from, served[at]};
                if (j > 0) at = walkedFrom[j][index(r.from)];
            }
            Choice choice;
            for (std::size_t j = 0; j <= k; ++j) choice.journey.add(legs[j]);
            choice.cost = cost;
            for (std::size_t j = 0, kinds = 0, x = t; j <= k; ++j) {
                const Ride& r = rides[k - j][x];
                const std::size_t kind = std::size_t{1} << std::clamp(open[r.line]->transport, 0, 4);
                if (!(kinds & kind)) choice.fare += ticket[r.line];
                kinds |= kind;
                if (j < k) x = walkedFrom[k - j][index(r.from)];
            }
            best = choice;
        }
        if (k + 1 == kMaxLegs) break;
        // Changing: on foot to a stop close by, maybe the same.
        for (std::size_t t = 0; t < n; ++t) {
            if (off[k][t] >= least) continue;
            const Vec3 p = sites()[served[t]].position;
            for (std::size_t u = 0; u < n; ++u) {
                const float d = u == t ? 0 : distance(p, sites()[served[u]].position);
                if (d > std::max(catchment(sites()[served[t]].way), catchment(sites()[served[u]].way))) continue;
                if (const float then = off[k][t] + d * pace + draw(2, 3 - 0.8f * appeal[u]) * 6; then < ready[k + 1][u]) {
                    ready[k + 1][u] = then;
                    walkedFrom[k + 1][u] = t;
                }
            }
        }
    }
    return best;
}

bool Transit::valid(const Journey& j) const {
    if (j.empty()) return false;
    for (std::size_t i = 0; i < j.count; ++i) {
        const Line* l = line(j.legs[i].line);
        if (!l || !usable(*l) || !serves(*l, j.legs[i].from) || !serves(*l, j.legs[i].to)) return false;
    }
    return true;
}

void Transit::wait(std::uint32_t citizen, std::uint8_t kind, const Journey& j) {
    if (!valid(j)) {
        deserters_.push_back(citizen);
        return;
    }
    stops_[j.from()].queue.push_back({citizen, kind, j.legs[0].line, j.legs[0].to, 0, j.rest(), j.paid});
}

std::vector<Transit::PendingArrival> Transit::pendingArrivals() const {
    auto out=held_;
    for(auto& pending:out) pending.delayed=true;
    for(const auto& arrival:arrivals_) out.push_back({arrival,0});
    return out;
}

bool Transit::restorePassenger(const SavedPassenger& p,bool apply) {
    Line* l=find(p.line);
    if((!p.pendingArrival && (!l || !l->active || !serves(*l,p.destination))) || p.kind>=7 ||
       p.rest.size()>kMaxLegs || !std::isfinite(p.since) || p.since<0) return false;
    Journey rest; rest.paid=p.restPaid;
    for(const auto& leg:p.rest) rest.add({leg.line,leg.from,leg.to});
    // Validate topology here; opening hours and service may change while
    // the game UI restores the clock. Normal boarding rechecks usability.
    for(const auto& leg:p.rest) {
        const auto* next=line(leg.line);
        if(!next || !serves(*next,leg.from) || !serves(*next,leg.to)) return false;
    }
    if(p.pendingArrival) {
        if(p.stop>=stops_.size() || !stops_[p.stop].built || !std::isfinite(p.arrivalDelay) || p.arrivalDelay<0) return false;
        Arrival arrival{p.ride.citizen,p.stop,rest,p.paid,std::nullopt};
        if(p.arrivalFrom) arrival.from=Vec3{(*p.arrivalFrom)[0],(*p.arrivalFrom)[1],(*p.arrivalFrom)[2]};
        if(apply) {
            if(p.arrivalHeld || p.arrivalDelay>0) held_.push_back({arrival,p.arrivalDelay});
            else arrivals_.push_back(arrival);
        }
    } else if(p.vehicle==kNone) {
        if(p.stop>=stops_.size() || !stops_[p.stop].built || !serves(*l,p.stop)) return false;
        if(apply) stops_[p.stop].queue.push_back({p.ride.citizen,p.kind,p.line,p.destination,p.since,rest,p.paid});
    } else {
        if(p.vehicle>=l->vehicles.size() || l->vehicles[p.vehicle].car==kNone) return false;
        if(apply) l->vehicles[p.vehicle].aboard.push_back({p.ride.citizen,p.destination,p.kind,rest,p.paid});
    }
    return true;
}

void Transit::stand(Line& line, Vehicle& v, float seconds, Traffic& traffic, bool relief) {
    // Never cut a passenger's journey short to change trams.
    relief = relief && std::all_of(v.aboard.begin(), v.aboard.end(), [&](const Passenger& p) { return p.to == v.stop; });
    Stop& stop = stops_[v.stop];
    v.stood += seconds;
    const bool wasOpen = v.timer >= kLastBoarding;
    // One person leaves and one enters at a time, through different doors.
    v.exchange -= seconds;
    auto leaves = std::find_if(v.aboard.begin(), v.aboard.end(), [&](const Passenger& p) { return !line.serviceOpen || v.finishingService || p.to == v.stop || !serves(line, p.to); });
    // Those who have waited the longest of their patience go first.
    auto enters = stop.queue.end();
    for (auto w = stop.queue.begin(); w != stop.queue.end(); ++w)
        if (!relief && line.serviceOpen && !v.finishingService && w->line == line.id && (enters == stop.queue.end() || w->mood() > enters->mood())) enters = w;
    bool room = static_cast<int>(v.aboard.size()) < types_[v.type].capacity;
    const bool someone = leaves != v.aboard.end() || (enters != stop.queue.end() && room);
    if (v.broken > 0) { // nobody gets on or off; the doors open once it is repaired
        v.stood = 0;
        return;
    }
    if (someone) {
        v.timer = std::max(v.timer - seconds, kLastBoarding);
        if (!traffic.reserveTramCrossing(v.car, sites()[v.stop], seconds)) return;
        if (v.exchange > 0) return;
        v.exchange = kBoarding;
        std::vector<std::size_t> removedRanks;
        for (int door = 0; door < types_[v.type].doors; ++door) {
            if (door > 0) {
                // The next door: who else leaves and enters.
                leaves = std::find_if(v.aboard.begin(), v.aboard.end(), [&](const Passenger& p) { return !line.serviceOpen || v.finishingService || p.to == v.stop || !serves(line, p.to); });
                enters = stop.queue.end();
                for (auto w = stop.queue.begin(); w != stop.queue.end(); ++w)
                    if (!relief && line.serviceOpen && !v.finishingService && w->line == line.id && (enters == stop.queue.end() || w->mood() > enters->mood())) enters = w;
                room = static_cast<int>(v.aboard.size()) < types_[v.type].capacity;
                if (leaves == v.aboard.end() && (enters == stop.queue.end() || !room)) break;
            }
            std::optional<Stop::Waiting> changing;
            if (leaves != v.aboard.end()) doorUses_.push_back({v.car, leaves->citizen, v.stop, leaves->kind, door, false, 0});
            if (leaves != v.aboard.end()) {
                // Someone who changes lines here waits for the next one, the ticket already paid;
                // at another stop, they walk there first.
                Journey rest = leaves->rest;
                rest.paid = leaves->paid;
                if (leaves->to == v.stop && valid(rest)) {
                    if (rest.from() == v.stop)
                        changing = Stop::Waiting{leaves->citizen, leaves->kind, rest.legs[0].line, rest.legs[0].to, 0, rest.rest(), rest.paid};
                    else
                        arrivals_.push_back({leaves->citizen, v.stop, rest, leaves->paid, std::nullopt});
                } else {
                    arrivals_.push_back({leaves->citizen, v.stop, {}, leaves->paid, std::nullopt});
                }
                v.aboard.erase(leaves);
            }
            if (enters != stop.queue.end() && room) {
                // One ticket pays for all the lines of a kind: the original tells the vehicle "already paid".
                const auto kind = static_cast<std::uint8_t>(1u << std::clamp(line.transport, 0, 4));
                v.aboard.push_back({enters->citizen, enters->to, enters->kind, enters->rest, static_cast<std::uint8_t>(enters->paid | kind)});
                line.waited += static_cast<double>(enters->since);
                Line::Use& use = line.use[v.stop];
                ++use.carried;
                use.waited += static_cast<double>(enters->since);
                boardings_.push_back({line.id, static_cast<std::size_t>(&v - line.vehicles.data()), enters->kind, enters->citizen, v.id, enters->since, (enters->paid & kind) != 0});
                line.changed += enters->paid != 0;
                ++line.carried;
                ++v.carried;
                // Keep each walker's position before this batch started
                // removing people from the queue.
                auto rank = static_cast<std::size_t>(enters - stop.queue.begin());
                for (auto i : removedRanks) if (i <= rank) ++rank;
                removedRanks.insert(std::lower_bound(removedRanks.begin(), removedRanks.end(), rank), rank);
                doorUses_.push_back({v.car, enters->citizen, v.stop, enters->kind, door, true, rank});
                stop.queue.erase(enters);
            }
            if (changing) stop.queue.push_back(*changing);
        }
        return;
    }
    v.timer -= seconds;
    if (wasOpen && v.timer < kLastBoarding && v.car != kNone) doorEvents_.push_back({v.car, v.stop, true});
    if (v.timer > 0 || line.stops.size() < 2) return;
    if (!line.serviceOpen || v.finishingService) {
        withdraw(v, traffic);
        return;
    }
    if (relief) return; // hand over at this stop after all vehicles have stepped
    // Next stop that can be reached.
    const auto here = std::find(line.stops.begin(), line.stops.end(), v.stop);
    const std::size_t at = here == line.stops.end() ? line.stops.size() - 1 : static_cast<std::size_t>(here - line.stops.begin());
    const auto leave = [&] {
        for (std::size_t k = 1; k <= line.stops.size(); ++k) {
            const std::uint32_t next = line.stops[(at + k) % line.stops.size()];
            const RoadNetwork::StopSite& site = sites()[next];
            if (next == v.stop || !traffic.proceed(v.car, site.segment, site.halt, site.alternative, site.alternativeHalt)) continue;
            v.stop = next;
            v.standing = false;
            return true;
        }
        return false;
    };
    if (leave()) return;
    // A dock has a lane on each side, coming in and going out the other way
    // (the line's hops start from either): a boat that came in on one turns
    // round onto the other.
    const RoadNetwork::StopSite& dock = sites()[v.stop];
    if (dock.way == RoadNetwork::Water && dock.alternative != RoadNetwork::kNone)
        if (const Traffic::Car* car = traffic.find(v.car))
            if (traffic.turnAround(v.car, car->path.back() == dock.segment ? dock.alternative : dock.segment) && leave()) return;
    v.timer = kStopTime; // no way out: try again later
}

void Transit::holdVehicle(std::uint32_t car, float seconds) {
    for (Line& l : lines_)
        for (Vehicle& v : l.vehicles)
            if (v.car == car && v.standing) v.timer = std::max(v.timer, seconds);
}

void Transit::delayArrival(std::uint32_t citizen, float seconds, std::optional<Vec3> from) {
    const auto it = std::find_if(arrivals_.begin(), arrivals_.end(), [&](const Arrival& a) { return a.citizen == citizen; });
    if (it == arrivals_.end()) return;
    Held h{*it, seconds};
    h.arrival.from = from;
    arrivals_.erase(it);
    held_.push_back(std::move(h));
}

Vec3 Transit::walkPoint(std::uint32_t stop, Vec3 toward) const {
    const RoadNetwork::StopSite& site = sites()[stop];
    if (!climbs(stop) || entrances_.empty()) return site.position;
    // An entrance of the station: within 75 m of the platform, half the
    // length of a station and some (an OpenCiM choice: the engine's rule for
    // the entrance people use is not known).
    std::optional<Vec3> best;
    for (const Vec3& e : entrances_)
        if (distance(e, site.position) < 75 && (!best || distance(e, toward) < distance(*best, toward))) best = e;
    return best.value_or(site.position);
}

void Transit::step(float seconds, Traffic& traffic) {
    // Those still coming out of a door.
    for (Held& h : held_) h.left -= seconds;
    for (auto it = held_.begin(); it != held_.end();) {
        if (it->left > 0) {
            ++it;
            continue;
        }
        arrivals_.push_back(std::move(it->arrival));
        it = held_.erase(it);
    }
    for (const std::uint32_t car : traffic.takeHalts())
        for (Line& l : lines_)
            for (Vehicle& v : l.vehicles)
                if (v.car == car) {
                    ++v.stopsSinceLaunch;
                    v.standing = true;
                    v.timer = kStopTime;
                    v.stood = 0;
                    v.exchange = kBoarding; // the doors open
                    if (v.failing) {
                        v.failing = false;
                        v.broken = kRepair;
                        ++v.breakdowns;
                        breakdowns_.push_back({l.id, static_cast<std::size_t>(&v - l.vehicles.data())});
                    } else {
                        doorEvents_.push_back({car, v.stop, false});
                    }
                }
    // Queue by physical section, including when several lines share it.
    struct Dispatch {
        bool occupied = false;
        Vehicle* next = nullptr;
        Line* nextLine = nullptr;
        Vehicle* retiring = nullptr;
    };
    std::map<std::uint32_t, Dispatch> dispatch;
    for (Line& l : lines_) {
        if (!l.active || !l.closed || l.shuttleSection == kNone) continue;
        auto& slot = dispatch[l.shuttleSection];
        for (Vehicle& v : l.vehicles) {
            if (v.car != kNone) slot.occupied = true;
            else if (l.serviceOpen) {
                v.dispatchWait += seconds;
                if (!slot.next || v.dispatchWait > slot.next->dispatchWait) {
                    slot.next = &v;
                    slot.nextLine = &l;
                }
            }
        }
    }
    const auto launch = [&](Line& line, Vehicle& v) {
        if (!line.serviceOpen || line.stops.empty()) return;
        if (!serves(line, v.stop)) v.stop = line.stops.front();
        if (v.car == kNone) {
            const auto& site = sites()[v.stop];
            v.car = traffic.launch(types_[v.type].model, site.segment, site.halt, {1, 1, 1});
            if (v.car == kNone) return;
        }
        v.standing = true;
        v.stood = v.dispatchWait = 0;
        v.stopsSinceLaunch = 0;
        v.exchange = kBoarding;
        v.timer = kStopTime;
    };
    for (Line& l : lines_) {
        if (!l.active || !l.closed) continue;
        auto* slot = l.shuttleSection == kNone ? nullptr : &dispatch.at(l.shuttleSection);
        for (Vehicle& v : l.vehicles) {
            if (v.broken > 0) v.broken = std::max(0.0f, v.broken - seconds);
            if (const Traffic::Car* car = traffic.find(v.car)) {
                if (car->crashed) {
                    // A wreck stands 60 s, then the line takes it away and it
                    // sets out again as a new one does.
                    if (!car->kept && car->waiting >= Traffic::kLineWreckSeconds) {
                        v.failing = false;
                        withdraw(v, traffic);
                    }
                    continue;
                }
                v.metres += static_cast<double>(car->speed * seconds);
                // Only a moving vehicle breaks down.
                const float chance = realisticWear_ ? realisticBreakdownChance(v.condition, v.upkeep < 0 ? 50.0f : v.upkeep) : breakdownChance(v.condition);
                if (!v.standing && !v.failing && random_.unit() < chance * seconds) v.failing = true;
            } else if (v.car != kNone) {
                // A network edit can remove the traffic object between
                // steps. Retain the fleet record and its passengers.
                v.car = kNone;
                v.standing = false;
                // An empty tram can re-enter in the largest gap instead
                // of spawning immediately in front of an approaching tram.
                if (l.transport == 1 && !slot && v.aboard.empty() && !l.stops.empty()) {
                    v.stop = kNone;
                    v.stop = l.stops[spreadStart(l)];
                }
            }
            if (v.car == kNone) {
                if (!slot) launch(l, v);
            } else if (v.standing) {
                const bool relief = slot && slot->next && v.stopsSinceLaunch >= l.stops.size();
                stand(l, v, seconds, traffic, relief);
                if (relief && v.standing && v.timer <= 0 && v.aboard.empty() && v.broken <= 0)
                    slot->retiring = &v;
            }
        }
    }
    // A shuttle with no passing place changes over in a single step.
    // Keep the physical tram and its reservations for an identical model
    // serving this stop. Never hand over while a passenger is still aboard.
    for (auto& [section, slot] : dispatch) {
        if (!slot.next || (slot.occupied && !slot.retiring)) continue;
        Vehicle& next = *slot.next;
        if (auto* old = slot.retiring) {
            if (serves(*slot.nextLine, old->stop)) {
                next.stop = old->stop;
                if (next.type == old->type) {
                    next.car = std::exchange(old->car, kNone);
                    old->standing = false;
                }
            }
            if (old->car != kNone) withdraw(*old, traffic);
        }
        launch(*slot.nextLine, next);
    }
    for (Stop& stop : stops_) {
        std::erase_if(stop.gone, [&](Stop::Gone& g) { return (g.seconds -= seconds) <= 0; });
        if (stop.queue.empty()) continue;
        for (Stop::Waiting& w : stop.queue) w.since += seconds;
        std::erase_if(stop.queue, [&](const Stop::Waiting& w) {
            if (w.since <= static_cast<float>(patience(w.citizen))) return false;
            stop.gone.push_back({w.line, kGone});
            deserters_.push_back(w.citizen);
            angry_.push_back({w.citizen, static_cast<std::uint32_t>(&stop - stops_.data())});
            return true;
        });
    }
}

void Transit::repair(const Breakdown& b, float seconds) {
    Line* l = find(b.line);
    if (!l || b.vehicle >= l->vehicles.size()) return;
    Vehicle& v = l->vehicles[b.vehicle];
    v.broken = std::max(0.0f, seconds);
}

void Transit::credit(const Boarding& b, std::int64_t cents) {
    Line* l = find(b.line);
    if (l && b.vehicle < l->vehicles.size()) l->vehicles[b.vehicle].earned += cents;
}

void Transit::closeMonth(const std::array<int, 5>& care) {
    for (Line& l : lines_)
        for (Vehicle& v : l.vehicles) {
            const int c = care[static_cast<std::size_t>(std::clamp(types_[v.type].transport, 0, 4))];
            if (realisticWear_) {
                // Without the scripts the age is not known: counted as new.
                v.upkeep = static_cast<float>(c);
                v.condition = Company::realisticWear(v.condition, v.worn, v.metres - v.monthStart, types_[v.type].reliability, c, 0);
            } else {
                v.condition = Company::wear(v.condition, v.metres, types_[v.type].reliability, c);
            }
            v.monthStart = v.metres;
            v.earnedLastMonth = std::exchange(v.earned, 0);
        }
}

void Transit::setUpkeep(std::uint32_t id, std::size_t vehicle, float upkeep) {
    Line* l = find(id);
    if (l && vehicle < l->vehicles.size()) l->vehicles[vehicle].upkeep = std::clamp(upkeep, 0.0f, 100.0f);
}

float Transit::wearMonth(std::uint32_t id, std::size_t vehicle, float reliability, int care, double ageYears) {
    Line* l = find(id);
    if (!l || vehicle >= l->vehicles.size()) return 1;
    Vehicle& v = l->vehicles[vehicle];
    v.upkeep = static_cast<float>(std::clamp(care, 0, 100));
    v.condition = Company::realisticWear(v.condition, v.worn, v.metres - v.monthStart, reliability, care, ageYears);
    v.monthStart = v.metres;
    return v.condition;
}

} // namespace ocim
