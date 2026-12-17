// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Transit.h"

#include "sim/Company.h"

#include <algorithm>
#include <cmath>

namespace ocim {
namespace {

constexpr float kCruise = 10;         // m/s between two stops, for estimates only
constexpr float kPerStop = 8;         // seconds lost at a stop, idem

float flat(Vec3 a, Vec3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); }

bool serves(const Transit::Line& line, std::uint32_t stop) { return std::find(line.stops.begin(), line.stops.end(), stop) != line.stops.end(); }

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
    for (std::uint32_t i = 0; i < stops_.size(); ++i)
        if (sites()[i].way != way || sites()[i].removed) continue;
        else if (const float d = flat(sites()[i].position, point); d < reach) {
            reach = d;
            best = i;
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

bool Transit::removeStop(std::uint32_t stop) {
    if (stop >= stops_.size() || !stops_[stop].built || stops_[stop].original) return false;
    if (std::any_of(lines_.begin(), lines_.end(), [&](const Line& l) { return serves(l, stop); })) return false;
    stops_[stop].built = false;
    return true;
}

std::uint32_t Transit::createLine(int transport) {
    Line line;
    line.id = nextLine_++;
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

void Transit::takeStopOff(std::uint32_t id, std::size_t index) {
    Line* l = find(id);
    if (!l || index >= l->stops.size()) return;
    l->stops.erase(l->stops.begin() + static_cast<std::ptrdiff_t>(index));
    updateHops(*l);
    disappoint(*l);
}

bool Transit::addVehicle(std::uint32_t id, std::uint16_t type, std::size_t at, float condition, double metres) {
    Line* l = find(id);
    if (!l || l->stops.size() < 2 || type >= types_.size() || types_[type].transport != l->transport) return false;
    Vehicle v;
    v.type = type;
    v.condition = condition;
    v.metres = metres;
    v.stop = l->stops[at % l->stops.size()];
    l->vehicles.push_back(std::move(v));
    return true;
}

void Transit::removeVehicle(std::uint32_t id, std::size_t index, Traffic& traffic) {
    Line* l = find(id);
    if (!l || index >= l->vehicles.size()) return;
    withdraw(l->vehicles[index], traffic);
    l->vehicles.erase(l->vehicles.begin() + static_cast<std::ptrdiff_t>(index));
    disappoint(*l);
}

std::size_t Transit::inDepot(int transport) const {
    return static_cast<std::size_t>(std::count_if(depot_.begin(), depot_.end(), [&](const Vehicle& v) { return types_[v.type].transport == transport; }));
}

bool Transit::store(std::uint16_t type) {
    if (type >= types_.size() || inDepot(types_[type].transport) >= kDepotPlaces) return false;
    Vehicle v;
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
    v.stop = l->stops.front();
    l->vehicles.push_back(std::move(v));
    return true;
}

void Transit::removeFromDepot(std::size_t index) {
    if (index < depot_.size()) depot_.erase(depot_.begin() + static_cast<std::ptrdiff_t>(index));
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
    for (const Passenger& p : v.aboard) arrivals_.push_back({p.citizen, v.stop});
    v.aboard.clear();
    if (v.car != kNone) traffic.remove(v.car);
    v.car = kNone;
    v.standing = false;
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
    }
}

bool Transit::usable(const Line& line) const {
    return line.active && line.stops.size() > 1 && !line.vehicles.empty() &&
           std::none_of(line.hops.begin(), line.hops.end(), [](const Hop& h) { return h.route.empty(); });
}

float Transit::loop(const Line& line) const {
    float sum = 0;
    for (const Hop& h : line.hops) sum += h.seconds;
    return sum;
}

float Transit::attractiveness(std::uint32_t stop) const {
    const int way = sites()[stop].way;
    const float care = static_cast<float>(stopCare_[static_cast<std::size_t>(std::clamp(way, 0, 4))]);
    return stops_[stop].attractiveness * (1.167f - 0.2f / (care * 0.01f + 0.2f));
}

std::optional<Transit::Choice> Transit::plan(Vec3 from, Vec3 to, const Rider& rider, float limit) const {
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
        if (usable(l)) {
            open.push_back(&l);
            float q = 0;
            for (const Vehicle& v : l.vehicles) q += types_[v.type].attractiveness * v.condition;
            quality.push_back(q / static_cast<float>(l.vehicles.size()));
            ticket.push_back(std::max(1.0f, tickets_[static_cast<std::size_t>(std::clamp(l.transport, 0, 4))] - 200) * rider.significance);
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
    struct Ride { std::size_t line = 0; std::uint32_t from = kNone; };
    std::array<std::vector<float>, kMaxLegs> ready, off;
    std::array<std::vector<Ride>, kMaxLegs> rides;
    std::array<std::vector<std::size_t>, kMaxLegs> walkedFrom; // stop got off at, before boarding here
    for (std::size_t k = 0; k < kMaxLegs; ++k) {
        ready[k].assign(n, kNever);
        off[k].assign(n, kNever);
        rides[k].assign(n, {});
        walkedFrom[k].assign(n, n);
    }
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
                float ride = start + ticket[i];
                for (std::size_t q = 1; q < count; ++q) {
                    // Each stretch at a random share over its time, 5 s more at each stop passed.
                    ride += draw(1, 2 - 0.8f * quality[i]) * l.hops[(a + q - 1) % count].seconds + (q > 1 ? 5.0f : 0.0f);
                    if (ride >= least) break; // it only gets dearer
                    const std::uint32_t stop = l.stops[(a + q) % count];
                    if (stop == l.stops[a]) continue;
                    const std::size_t t = index(stop);
                    if (ride < off[k][t]) {
                        off[k][t] = ride;
                        rides[k][t] = {i, l.stops[a]};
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

void Transit::stand(Line& line, Vehicle& v, float seconds, Traffic& traffic) {
    Stop& stop = stops_[v.stop];
    // One person leaves and one enters at a time, through different doors.
    v.exchange -= seconds;
    const auto leaves = std::find_if(v.aboard.begin(), v.aboard.end(), [&](const Passenger& p) { return p.to == v.stop || !serves(line, p.to); });
    const auto enters = std::find_if(stop.queue.begin(), stop.queue.end(), [&](const Stop::Waiting& w) { return w.line == line.id; });
    const bool room = static_cast<int>(v.aboard.size()) < types_[v.type].capacity;
    const bool someone = leaves != v.aboard.end() || (enters != stop.queue.end() && room);
    if (someone) {
        v.timer = kStopTime;
        if (v.exchange > 0) return;
        v.exchange = kBoarding;
        std::optional<Stop::Waiting> changing;
        if (leaves != v.aboard.end()) {
            // Someone who changes lines here waits for the next one, the ticket already paid;
            // at another stop, they walk there first.
            const Journey& rest = leaves->rest;
            if (leaves->to == v.stop && valid(rest)) {
                if (rest.from() == v.stop)
                    changing = Stop::Waiting{leaves->citizen, leaves->kind, rest.legs[0].line, rest.legs[0].to, 0, rest.rest(), true};
                else
                    arrivals_.push_back({leaves->citizen, v.stop, rest});
            } else {
                arrivals_.push_back({leaves->citizen, v.stop});
            }
            v.aboard.erase(leaves);
        }
        if (enters != stop.queue.end() && room) {
            v.aboard.push_back({enters->citizen, enters->to, enters->kind, enters->rest});
            line.waited += static_cast<double>(enters->since);
            // A ticket is paid once for the whole trip: the original tells the vehicle "already paid".
            if (!enters->paid) boardings_.push_back({line.id, static_cast<std::size_t>(&v - line.vehicles.data()), enters->kind});
            else ++line.changed;
            ++line.carried;
            ++v.carried;
            stop.queue.erase(enters);
        }
        if (changing) stop.queue.push_back(*changing);
        return;
    }
    v.timer -= seconds;
    if (v.timer > 0 || line.stops.size() < 2) return;
    // Next stop that can be reached.
    const auto here = std::find(line.stops.begin(), line.stops.end(), v.stop);
    const std::size_t at = here == line.stops.end() ? line.stops.size() - 1 : static_cast<std::size_t>(here - line.stops.begin());
    for (std::size_t k = 1; k <= line.stops.size(); ++k) {
        const std::uint32_t next = line.stops[(at + k) % line.stops.size()];
        const RoadNetwork::StopSite& site = sites()[next];
        if (next == v.stop || !traffic.proceed(v.car, site.segment, site.halt, site.alternative, site.alternativeHalt)) continue;
        v.stop = next;
        v.standing = false;
        return;
    }
    v.timer = kStopTime; // no way out: try again later
}

void Transit::step(float seconds, Traffic& traffic) {
    for (const std::uint32_t car : traffic.takeHalts())
        for (Line& l : lines_)
            for (Vehicle& v : l.vehicles)
                if (v.car == car) {
                    v.standing = true;
                    v.timer = kStopTime;
                    v.exchange = kBoarding; // the doors open
                }
    for (Line& l : lines_) {
        if (!l.active) continue;
        for (Vehicle& v : l.vehicles) {
            if (v.broken > 0) v.broken = std::max(0.0f, v.broken - seconds);
            if (const Traffic::Car* car = traffic.find(v.car)) {
                v.metres += static_cast<double>(car->speed * seconds);
                // Only a moving vehicle breaks down.
                const VehicleType& t = types_[v.type];
                const float chance = (1 - v.condition) * (1.2f - t.reliability) * kBreakdowns * seconds / Company::kDay;
                if (!v.standing && v.broken <= 0 && car->speed > 1 && random_.unit() < chance) {
                    v.broken = 1; // until repair() says how long
                    ++v.breakdowns;
                    breakdowns_.push_back({l.id, static_cast<std::size_t>(&v - l.vehicles.data())});
                }
            }
            if (v.car == kNone) {
                if (l.stops.empty()) continue;
                if (!serves(l, v.stop)) v.stop = l.stops.front();
                v.car = traffic.launch(types_[v.type].model, sites()[v.stop].segment, sites()[v.stop].halt, {1, 1, 1});
                v.standing = v.car != kNone;
                v.timer = kStopTime;
            } else if (v.standing) {
                stand(l, v, seconds, traffic);
            }
        }
    }
    for (Stop& stop : stops_) {
        if (stop.queue.empty()) continue;
        for (Stop::Waiting& w : stop.queue) w.since += seconds;
        std::erase_if(stop.queue, [&](const Stop::Waiting& w) {
            if (w.since < kPatience) return false;
            deserters_.push_back(w.citizen);
            return true;
        });
    }
}

void Transit::repair(const Breakdown& b, float seconds, Traffic& traffic) {
    Line* l = find(b.line);
    if (!l || b.vehicle >= l->vehicles.size()) return;
    Vehicle& v = l->vehicles[b.vehicle];
    v.broken = std::max(0.0f, seconds);
    if (v.car != kNone) traffic.stall(v.car, v.broken);
}

void Transit::credit(const Boarding& b, std::int64_t cents) {
    Line* l = find(b.line);
    if (l && b.vehicle < l->vehicles.size()) l->vehicles[b.vehicle].earned += cents;
}

void Transit::closeMonth(const std::array<int, 5>& care) {
    for (Line& l : lines_)
        for (Vehicle& v : l.vehicles) {
            v.condition = Company::wear(v.condition, v.metres, types_[v.type].reliability, care[static_cast<std::size_t>(std::clamp(types_[v.type].transport, 0, 4))]);
            v.earnedLastMonth = std::exchange(v.earned, 0);
        }
}

} // namespace ocim
