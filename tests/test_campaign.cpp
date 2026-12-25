// SPDX-License-Identifier: GPL-3.0-or-later
#include "CampaignFixture.h"
#include "steam/SteamLocator.h"
#include <numeric>
#include <queue>
#include <unordered_map>
#include <tuple>

using namespace ocim;

namespace {
Vfs* campaignFiles() {
    static auto files = [] {
        auto vfs = std::make_unique<Vfs>();
        const auto install = locateGame();
        if (!install || !validate(*install).ok()) vfs.reset();
        else vfs->mountGame(install->dataDir);
        return vfs;
    }();
    if (!files) std::puts("SKIPPED: game not installed");
    return files.get();
}

class RemainingCampaign : public campaign::Fixture {
public:
    using Fixture::Fixture;
    void retireWorn(float minimum) {
        const auto fleet = eval("MAIN.$gameData.$ownVehicles").map();
        REQUIRE(fleet);
        std::vector<std::string> sell;
        for (const auto& [id, value] : fleet->items)
            if (value.map()->at("condition").toFloat() < minimum) sell.push_back(script::toSource(id));
        for (const auto& id : sell) {
            REQUIRE(engine.act("run:foreach (MAIN.$grid.lines.children()) { $line = current; foreach ($line.getVehicles()) { if (.$id == " + id + ") { MAIN.$linepanel.selectLine($line); MAIN.$linepanel.deleteVehicle(" + id + "); break; } } } MAIN.$vehiclepanel.sellVehicle(" + id + ");"));
            REQUIRE_FALSE(eval("defined MAIN.$gameData.$ownVehicles[" + id + "]").truthy());
        }
    }
    void fares(int cents) {
        REQUIRE(engine.act("run:MAIN.$hqpanel.selectTab(3);"));
        for (int mode = 0; mode < 5; ++mode)
            REQUIRE(engine.act("run:MAIN.$hqpanel.$tabs[3].changeTicketPrice(" + std::to_string(mode) + ", " + std::to_string(cents) + ");"));
    }
    void advertise() {
        REQUIRE(engine.act("run:MAIN.$hqpanel.selectTab(4);"));
        const auto price = eval("(int(MAIN.$hqpanel.$tabs[4].$slider.$value) + 2) * MAIN.$economy.getPrice(int(MAIN.$gameData.$availableCampaigns[MAIN.$hqpanel.$tabs[4].$selectedAd][1] * MAIN.$grid.citizens.count))").toInt();
        REQUIRE(price > 0);
        fund(price + 200000);
        REQUIRE(engine.act("run:MAIN.$hqpanel.$tabs[4].startCampaign();"));
        REQUIRE(eval("#MAIN.$gameData.$advertisingCampaigns").toInt() > 0);
    }
    void commuters(int count = 12, bool borrowReserve = true, bool frequent = true, float minimumDistance = 300) {
        auto grid = engine.grid();
        auto& sim = *grid->simulation();
        std::map<std::uint32_t, std::uint32_t> nearest;
        const auto siteOf = [&](std::uint32_t place) {
            auto [entry, added] = nearest.emplace(place, Transit::kNone);
            if (added && place < grid->city()->placements.size())
                entry->second = sim.transit().nearestSite(grid->city()->placements[place].position, 90, RoadNetwork::Road);
            return entry->second;
        };
        std::map<std::pair<std::uint32_t, std::uint32_t>, int> demand;
        for (std::uint32_t id = 0; id < sim.citizens().count(); ++id) {
            const auto info = sim.citizens().info(id);
            const auto home = siteOf(info.home), work = siteOf(info.work);
            if (home == Transit::kNone || work == Transit::kNone || home == work) continue;
            const float distance = Transit::distance(sim.transit().sites()[home].position, sim.transit().sites()[work].position);
            if (distance < minimumDistance || distance > 2400) continue;
            ++demand[{home, work}];
        }
        std::vector<std::pair<std::pair<std::uint32_t, std::uint32_t>, int>> ranked(demand.begin(), demand.end());
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        if (borrowReserve) fund(3000000, false);
        std::set<std::uint32_t> origins;
        for (const auto& [pair, weight] : ranked) {
            if (static_cast<int>(origins.size()) >= count) break;
            if (origins.contains(pair.first)) continue;
            const auto from = sim.transit().sites()[pair.first].position, to = sim.transit().sites()[pair.second].position;
            if (roadSites({from, to}).empty()) continue;
            std::fprintf(stderr, "commuter service: %d assigned workers, %.0f metres apart\n", weight, static_cast<double>(Transit::distance(from, to)));
            bus({from, to}, 1, "", 1, false, frequent);
            origins.insert(pair.first);
        }
        REQUIRE(static_cast<int>(origins.size()) == count);
    }
    void coverageNetwork(bool financial = false) {
        auto grid = engine.grid();
        auto& sim = *grid->simulation();
        struct Endpoint { Vec3 position; int weight; bool covered = false; };
        struct Candidate { std::uint32_t site; int score; std::vector<std::size_t> endpoints; };
        std::map<std::uint32_t, int> weights;
        for (std::uint32_t id = 0; id < sim.citizens().count(); ++id) {
            const auto info = sim.citizens().info(id);
            for (const auto place : {info.home, info.work, info.start, info.target})
                if (place < grid->city()->placements.size()) ++weights[place];
        }
        std::vector<Endpoint> endpoints;
        std::map<std::pair<int, int>, std::vector<std::size_t>> buckets;
        int total = 0;
        for (const auto& [place, weight] : weights) {
            const auto position = grid->city()->placements[place].position;
            buckets[{static_cast<int>(position.x / 100), static_cast<int>(position.z / 100)}].push_back(endpoints.size());
            endpoints.push_back({position, weight}); total += weight;
        }
        std::vector<Candidate> candidates;
        std::vector<std::vector<std::size_t>> owners(endpoints.size());
        std::priority_queue<std::pair<int, std::size_t>> queue;
        for (std::uint32_t site = 0; site < sim.transit().sites().size(); ++site) {
            const auto& stop = sim.transit().sites()[site];
            if (stop.removed || stop.way != RoadNetwork::Road || sim.stopModel(site, 0).empty()) continue;
            Candidate candidate{site, 0, {}};
            const int x = static_cast<int>(stop.position.x / 100), z = static_cast<int>(stop.position.z / 100);
            for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                const auto found = buckets.find({x + dx, z + dz});
                if (found == buckets.end()) continue;
                for (const auto endpoint : found->second)
                    if (Transit::distance(endpoints[endpoint].position, stop.position) <= 90) {
                        candidate.endpoints.push_back(endpoint); candidate.score += endpoints[endpoint].weight;
                    }
            }
            if (!candidate.score) continue;
            const auto index = candidates.size();
            for (const auto endpoint : candidate.endpoints) owners[endpoint].push_back(index);
            queue.push({candidate.score, index}); candidates.push_back(std::move(candidate));
        }
        std::vector<std::uint32_t> selected;
        int covered = 0;
        while (!queue.empty() && covered < total * 0.90) {
            const auto [score, index] = queue.top(); queue.pop();
            auto& candidate = candidates[index];
            if (score != candidate.score) continue;
            if (!score) break;
            selected.push_back(candidate.site);
            for (const auto endpoint : candidate.endpoints) {
                auto& point = endpoints[endpoint];
                if (point.covered) continue;
                point.covered = true; covered += point.weight;
                for (const auto owner : owners[endpoint]) {
                    auto& other = candidates[owner]; other.score -= point.weight;
                    queue.push({other.score, owner});
                }
            }
        }
        REQUIRE_FALSE(selected.empty());
        std::fprintf(stderr, "coverage network: %zu stops cover %.1f%% of weighted citizen endpoints\n", selected.size(), 100.0 * covered / total);
        std::vector<std::vector<std::uint32_t>> components;
        for (const auto site : selected) {
            bool assigned = false;
            for (auto& component : components) {
                const auto from = sim.transit().sites()[component.front()].segment, to = sim.transit().sites()[site].segment;
                if (from != to && (sim.network().route(from, to).empty() || sim.network().route(to, from).empty())) continue;
                component.push_back(site); assigned = true; break;
            }
            if (!assigned) components.push_back({site});
        }
        fund(financial ? 3500000 : 4500000, false);
        Vec3 centre{};
        for (const auto& endpoint : endpoints) centre = centre + endpoint.position * static_cast<float>(endpoint.weight);
        centre = centre * (1.0f / total);
        for (auto component : components) {
            if (financial) {
                const auto nearest = std::min_element(component.begin(), component.end(), [&](auto a, auto b) {
                    return Transit::distance(sim.transit().sites()[a].position, centre) < Transit::distance(sim.transit().sites()[b].position, centre);
                });
                std::iter_swap(component.begin(), nearest);
            }
            const auto hub = component.front(); component.erase(component.begin());
            if (financial) {
                std::vector<std::uint32_t> hubs{hub};
                for (std::uint32_t site = 0; site < sim.transit().sites().size(); ++site)
                    if (!sim.transit().sites()[site].removed && sim.transit().sites()[site].way == RoadNetwork::Road &&
                        Transit::distance(sim.transit().sites()[site].position, sim.transit().sites()[hub].position) < 45 && site != hub) hubs.push_back(site);
                std::size_t next = 0;
                for (const auto site : component) {
                    bool built = false;
                    for (std::size_t trial = 0; trial < hubs.size(); ++trial) {
                        const auto transfer = hubs[(next + trial) % hubs.size()];
                        const std::vector<Vec3> route{sim.transit().sites()[transfer].position, sim.transit().sites()[site].position};
                        if (roadSites(route).empty()) continue;
                        bus(route, 1, "", 1, false, true);
                        next = (next + trial + 1) % hubs.size(); built = true; break;
                    }
                    REQUIRE(built);
                }
                continue;
            }
            while (!component.empty()) {
                std::vector<Vec3> route{sim.transit().sites()[hub].position};
                while (!component.empty() && route.size() < 25) {
                    const auto nearest = std::min_element(component.begin(), component.end(), [&](auto a, auto b) {
                        return Transit::distance(route.back(), sim.transit().sites()[a].position) < Transit::distance(route.back(), sim.transit().sites()[b].position);
                    });
                    route.push_back(sim.transit().sites()[*nearest].position); component.erase(nearest);
                }
                bus(route, 1, "", 1, false, financial);
                const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("$validationBusLine").object());
                REQUIRE(line);
                for (const auto& hop : sim.transit().line(line->id)->hops) REQUIRE_FALSE(hop.route.empty());
            }
        }
    }
    void extraTramStops(const std::shared_ptr<script::Map>& goal) {
        service(1, 1);
        const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("$validationService").object());
        REQUIRE(line);
        auto grid = engine.grid(); auto& sim = *grid->simulation();
        std::set<std::uint32_t> track;
        for (const auto& hop : sim.transit().line(line->id)->hops) track.insert(hop.route.begin(), hop.route.end());
        const auto target = goal->at("originalNumber").toInt() + goal->at("targetNumber").toInt();
        for (std::uint32_t site = 0; site < sim.transit().sites().size() && eval("MAIN.$grid.lines.countStops(TRANSPORTLINE_MASK_TRAM, true)").toInt() < target; ++site) {
            const auto& stop = sim.transit().sites()[site];
            if (stop.removed || stop.way != RoadNetwork::Tram || sim.transit().stops()[site].built || !track.contains(stop.segment)) continue;
            pay(stopCost(site, 0)); REQUIRE(grid->buildStop(site, 0, "Campaign tram stop"));
            REQUIRE(sim.transit().extend(line->id, site)); grid->changed();
        }
        REQUIRE(eval("MAIN.$grid.lines.countStops(TRANSPORTLINE_MASK_TRAM, true)").toInt() >= target);
        run(6);
    }
    void tramPath(Vec3 from, Vec3 to) {
        auto grid = engine.grid(); auto& sim = *grid->simulation();
        const int width = grid->city()->map.width / 4, depth = grid->city()->map.depth / 4;
        const float spacing = grid->city()->map.cellSize * 4;
        const int nodes = width * depth;
        const auto position = [&](int node) { return Vec3{(node % width + 0.5f) * spacing, 0, (node / width + 0.5f) * spacing}; };
        const auto terminal = [&](Vec3 point) {
            std::vector<int> result;
            const auto anchor = sim.transit().nearestSite(point, 100, RoadNetwork::Tram);
            if (anchor != Transit::kNone) {
                const auto source = sim.transit().sites()[anchor].segment;
                std::set<int> unique;
                for (std::uint32_t id = 0; id < sim.network().segments().size(); ++id) {
                    const auto& segment = sim.network().segments()[id];
                    if (segment.way != RoadNetwork::Tram || sim.network().lanes()[segment.lane].removed ||
                        Transit::distance(segment.to, point) > 200) continue;
                    if (id != source && sim.network().route(source, id).empty()) continue;
                    const Vec3 middle = (segment.from + segment.to) * 0.5f;
                    const int x = static_cast<int>(middle.x / spacing), z = static_cast<int>(middle.z / spacing);
                    if (x >= 2 && z >= 2 && x < width - 2 && z < depth - 2) unique.insert(z * width + x);
                }
                if (!unique.empty()) return std::vector<int>(unique.begin(), unique.end());
            }
            const int x = static_cast<int>(point.x / spacing), z = static_cast<int>(point.z / spacing);
            for (int dz = -8; dz <= 8; ++dz) for (int dx = -8; dx <= 8; ++dx) {
                const int nx = x + dx, nz = z + dz;
                if (nx < 2 || nz < 2 || nx >= width - 2 || nz >= depth - 2) continue;
                const int node = nz * width + nx;
                if (Transit::distance(position(node), point) > 85) continue;
                for (const Vec3 along : {Vec3{24,0,0}, Vec3{0,0,24}, Vec3{-24,0,0}, Vec3{0,0,-24}})
                    if (sim.planRails(position(node), position(node) + along).refusal.empty()) { result.push_back(node); break; }
            }
            return result;
        };
        const auto starts = terminal(from), ends = terminal(to);
        REQUIRE_FALSE(starts.empty()); REQUIRE_FALSE(ends.empty());
        const std::set<int> targets(ends.begin(), ends.end());
        std::unordered_map<std::uint64_t, bool> legal;
        std::set<std::tuple<int, int, int>> blocked;
        constexpr int dx[] = {1,1,0,-1,-1,-1,0,1}, dz[] = {0,1,1,1,0,-1,-1,-1};
        constexpr auto none = std::numeric_limits<std::uint32_t>::max();
        for (int attempt = 0; attempt < 24; ++attempt) {
            std::vector<float> distance(static_cast<std::size_t>(nodes) * 9, std::numeric_limits<float>::infinity());
            std::vector<std::uint32_t> previous(distance.size(), none);
            std::priority_queue<std::pair<float, std::uint32_t>, std::vector<std::pair<float, std::uint32_t>>, std::greater<>> open;
            for (const auto node : starts) {
                const auto state = static_cast<std::uint32_t>(node * 9 + 8);
                distance[state] = Transit::distance(position(node), from);
                open.push({distance[state] + Transit::distance(position(node), to), state});
            }
            std::uint32_t found = none;
            int expanded = 0;
            while (!open.empty() && expanded < 300000) {
                const auto [cost, state] = open.top(); open.pop();
                const int node = state / 9, direction = state % 9;
                if (cost > distance[state] + Transit::distance(position(node), to) + 0.01f) continue;
                if (targets.contains(node)) { found = state; break; }
                ++expanded;
                for (int turn = 0; turn < 8; ++turn) {
                    const int angle = std::abs(turn - direction);
                    if (direction != 8 && std::min(angle, 8 - angle) > 2) continue;
                    if (blocked.contains({node, direction, turn})) continue;
                    for (const int length : {1,2,4,8,16,32}) {
                        const int x = node % width + dx[turn] * length, z = node / width + dz[turn] * length;
                        if (x < 2 || z < 2 || x >= width - 2 || z >= depth - 2) continue;
                        const int next = z * width + x;
                        const auto nextState = static_cast<std::uint32_t>(next * 9 + turn);
                        const float candidate = distance[state] + Transit::distance(position(node), position(next));
                        if (candidate >= distance[nextState]) continue;
                        const auto key = static_cast<std::uint64_t>(node) * nodes + next;
                        auto [entry, added] = legal.emplace(key, false);
                        if (added) {
                            const auto plan = sim.planRails(position(node), position(next));
                            entry->second = plan.refusal.empty() && !plan.way.empty() &&
                                Transit::distance(plan.way.front(), position(node)) < 1 && Transit::distance(plan.way.back(), position(next)) < 1;
                        }
                        if (!entry->second) continue;
                        distance[nextState] = candidate; previous[nextState] = state;
                        open.push({candidate + Transit::distance(position(next), to), nextState});
                    }
                }
            }
            INFO("tram search " << from.x << "," << from.z << " to " << to.x << "," << to.z << ", " << expanded << " states");
            REQUIRE(found != none);
            std::vector<std::uint32_t> path;
            for (auto state = found; state != none; state = previous[state]) path.push_back(state);
            std::reverse(path.begin(), path.end());
            auto preview = sim.layout();
            std::vector<MetroLayout::Plan> plans;
            bool refused = false;
            MetroLayout::RoadTool tool; tool.road = MetroLayout::Road::Tram;
            for (std::size_t i = 1; i < path.size(); ++i) {
                auto plan = preview.planRoad(position(path[i - 1] / 9), position(path[i] / 9), tool);
                if (!plan.refusal.empty()) {
                    blocked.emplace(path[i - 1] / 9, path[i - 1] % 9, path[i] % 9);
                    std::fprintf(stderr, "tram reroute %d: %s\n", attempt, plan.refusal.c_str());
                    refused = true; break;
                }
                if (!plan.pieces.empty()) { preview.apply(plan); plans.push_back(std::move(plan)); }
            }
            if (refused) continue;
            Money cost = 0;
            for (const auto& plan : plans) cost += std::max<Money>(0, constructionCost(plan));
            fund(cost + 500000);
            for (const auto& plan : plans) { pay(constructionCost(plan)); REQUIRE(sim.buildMetro(plan)); }
            grid->changed();
            std::fprintf(stderr, "tram connection: %zu construction steps, %d search states\n", plans.size(), expanded);
            return;
        }
        FAIL("No continuous legal tram construction found after rerouting");
    }
    void tramDestinations(const std::shared_ptr<script::Map>& goal, bool passengers) {
        auto grid = engine.grid(); auto& sim = *grid->simulation();
        std::vector<Vec3> points;
        for (int i = 0; i < 10; ++i) {
            const auto* point = goal->find("pos" + std::to_string(i));
            if (!point) break;
            points.push_back(grid->toMap(ui::vectorOf(*point)));
        }
        REQUIRE(points.size() >= 2);
        for (const auto point : points) service(1, 1, "", point);
        if (completed(goal->at("task").toString())) return;
        for (std::size_t i = 1; i < points.size(); ++i) {
            const auto first = sim.transit().nearestSite(points[i - 1], 100, RoadNetwork::Tram);
            const auto second = sim.transit().nearestSite(points[i], 100, RoadNetwork::Tram);
            REQUIRE(first != Transit::kNone); REQUIRE(second != Transit::kNone);
            if (sim.network().route(sim.transit().sites()[first].segment, sim.transit().sites()[second].segment).empty())
                tramPath(points[i - 1], points[i]);
        }
        std::vector<std::uint32_t> stops;
        for (const auto point : points) {
            const auto site = sim.transit().nearestSite(point, 100, RoadNetwork::Tram);
            REQUIRE(site != Transit::kNone);
            if (!sim.transit().stops()[site].built) { pay(stopCost(site, 0)); REQUIRE(grid->buildStop(site, 0, "Campaign destination")); }
            stops.push_back(site);
        }
        const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_TRAM)").object());
        REQUIRE(line);
        for (const auto site : stops) REQUIRE(sim.transit().extend(line->id, site));
        REQUIRE(sim.transit().extend(line->id, stops.front()));
        for (const auto& hop : sim.transit().line(line->id)->hops) REQUIRE_FALSE(hop.route.empty());
        if (passengers) {
            std::set<std::uint32_t> segments;
            for (const auto& hop : sim.transit().line(line->id)->hops) segments.insert(hop.route.begin(), hop.route.end());
            for (std::uint32_t site = 0; site < sim.transit().sites().size() && stops.size() < 15; ++site) {
                const auto& stop = sim.transit().sites()[site];
                if (stop.removed || stop.way != RoadNetwork::Tram || !segments.contains(stop.segment) ||
                    std::any_of(stops.begin(), stops.end(), [&](auto other) { return Transit::distance(stop.position, sim.transit().sites()[other].position) < 90; })) continue;
                if (!sim.transit().stops()[site].built) { pay(stopCost(site, 0)); REQUIRE(grid->buildStop(site, 0, "Campaign tram service")); }
                REQUIRE(sim.transit().extend(line->id, site)); stops.push_back(site);
            }
        }
        std::optional<std::uint16_t> type;
        for (std::uint16_t i = 0; i < sim.transit().types().size(); ++i)
            if (sim.onSale(i) && sim.transit().types()[i].transport == 1 && (!type || sim.vehiclePrice(i) < sim.vehiclePrice(*type))) type = i;
        REQUIRE(type);
        float circuit = 0; for (const auto& hop : sim.transit().line(line->id)->hops) circuit += hop.seconds;
        const int vehicles = passengers ? std::max(2, static_cast<int>(std::ceil(circuit / 128))) : 1;
        fund(vehicleCost(*type) * vehicles);
        engine.interpreter().globals["campaignTram"] = script::Value(std::static_pointer_cast<script::Object>(line));
        for (int i = 0; i < vehicles; ++i)
            REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + sim.transit().types()[*type].name + "\"; $bought = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($campaignTram, $bought);"));
        REQUIRE(engine.act("run:MAIN.$linepanel.togglePauseLine($campaignTram);"));
        REQUIRE(sim.transit().line(line->id)->active);
        run(30);
        CHECK(std::any_of(sim.transit().line(line->id)->vehicles.begin(), sim.transit().line(line->id)->vehicles.end(), [](const auto& vehicle) { return vehicle.metres > 1; }));
    }
    void passengerPorts(int mode, int copies) {
        auto grid = engine.grid(); auto& sim = *grid->simulation();
        struct Demand { int count = 0; Vec3 home{}, work{}; };
        std::map<std::tuple<int,int,int,int>, Demand> groups;
        const auto& places = grid->city()->placements;
        for (std::uint32_t citizen = 0; citizen < sim.citizens().count(); ++citizen) {
            const auto info = sim.citizens().info(citizen);
            if (info.home >= places.size() || info.work >= places.size()) continue;
            const auto home = places[info.home].position, work = places[info.work].position;
            if (Transit::distance(home, work) < 800) continue;
            auto& demand = groups[{static_cast<int>(home.x/150), static_cast<int>(home.z/150), static_cast<int>(work.x/150), static_cast<int>(work.z/150)}];
            ++demand.count; demand.home = demand.home + home; demand.work = demand.work + work;
        }
        std::vector<Demand> ranked;
        for (auto& [key, demand] : groups) {
            (void)key; demand.home = demand.home * (1.0f/demand.count); demand.work = demand.work * (1.0f/demand.count); ranked.push_back(demand);
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
        struct Landing { MetroLayout::Plan plan; Vec3 position; };
        const auto landing = [&](Vec3 point) -> std::optional<Landing> {
            for (int ring = 0; ring <= 120; ring += 12)
                for (int x = -ring; x <= ring; x += 12) for (int z = -ring; z <= ring; z += 12) {
                    if (std::max(std::abs(x),std::abs(z)) != ring) continue;
                    const auto at = point + Vec3{static_cast<float>(x),0,static_cast<float>(z)};
                    if (mode == RoadNetwork::Water) {
                        const int cx = static_cast<int>(at.x/grid->city()->map.cellSize), cz = static_cast<int>(at.z/grid->city()->map.cellSize);
                        if (cx < 12 || cz < 12 || cx + 12 >= static_cast<int>(grid->city()->map.width) || cz + 12 >= static_cast<int>(grid->city()->map.depth)) continue;
                        bool shore = false;
                        for (const auto [dx,dz] : {std::pair{8,0}, {-8,0}, {0,8}, {0,-8}})
                            shore |= grid->city()->map.cell(cx+dx,cz+dz).water();
                        if (!shore) continue;
                    }
                    for (int rotation = 0; rotation < 4; ++rotation) {
                        auto plan = sim.planStation(mode == RoadNetwork::Water ? "dock" : "heliport", at, rotation);
                        if (!plan.refusal.empty() || plan.pieces.empty()) continue;
                        for (const auto& piece : plan.pieces) if (piece.def->stop) {
                            const auto platform = sim.layout().place(piece).position;
                            if (Transit::distance(platform, point) <= 150) return Landing{std::move(plan), platform};
                        }
                    }
                }
            return std::nullopt;
        };
        std::vector<std::uint32_t> stops;
        for (std::size_t candidate = 0; candidate < ranked.size() && candidate < 300 && stops.empty(); ++candidate) {
            const auto first = landing(ranked[candidate].home);
            if (!first) continue;
            const auto second = landing(ranked[candidate].work);
            if (!second) continue;
            int potential = 0;
            for (std::uint32_t citizen = 0; citizen < sim.citizens().count(); ++citizen) {
                const auto info = sim.citizens().info(citizen);
                if (info.home >= places.size() || info.work >= places.size() || info.car >= 0) continue;
                const auto home = places[info.home].position, work = places[info.work].position;
                if ((Transit::distance(home,first->position) <= 150 && Transit::distance(work,second->position) <= 150) ||
                    (Transit::distance(work,first->position) <= 150 && Transit::distance(home,second->position) <= 150)) ++potential;
            }
            if (potential < 6) continue;
            std::fprintf(stderr, "passenger ports: %d assigned commuters without a car\n", potential);
            fund(constructionCost(first->plan) + constructionCost(second->plan) + 500000);
            for (const auto* port : {&*first, &*second}) {
                const auto before = sim.transit().sites().size();
                pay(constructionCost(port->plan)); REQUIRE(sim.buildMetro(port->plan));
                const auto previous = stops.size();
                for (std::uint32_t site = static_cast<std::uint32_t>(before); site < sim.transit().sites().size(); ++site)
                    if (!sim.transit().sites()[site].removed && sim.transit().sites()[site].way == mode && sim.transit().stops()[site].built) stops.push_back(site);
                REQUIRE(stops.size() == previous + 1);
            }
            grid->changed();
            const auto a = sim.transit().sites()[stops[0]].segment, b = sim.transit().sites()[stops[1]].segment;
            if (sim.network().route(a,b).empty() || sim.network().route(b,a).empty()) stops.clear();
        }
        REQUIRE(stops.size() == 2);
        std::optional<std::uint16_t> type;
        for (std::uint16_t i = 0; i < sim.transit().types().size(); ++i)
            if (sim.onSale(i) && sim.transit().types()[i].transport == mode && (!type || sim.vehiclePrice(i) < sim.vehiclePrice(*type))) type = i;
        REQUIRE(type); fund(vehicleCost(*type) * copies);
        for (int copy = 0; copy < copies; ++copy) {
            const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(" + std::to_string(mode) + ")").object());
            REQUIRE(line);
            for (const auto stop : stops) REQUIRE(sim.transit().extend(line->id, stop));
            REQUIRE(sim.transit().extend(line->id, stops.front()));
            for (const auto& hop : sim.transit().line(line->id)->hops) REQUIRE_FALSE(hop.route.empty());
            engine.interpreter().globals["passengerPortLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
            REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + sim.transit().types()[*type].name + "\"; $bought = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($passengerPortLine, $bought); MAIN.$linepanel.togglePauseLine($passengerPortLine);"));
            REQUIRE(sim.transit().line(line->id)->active);
        }
        run(10);
    }
    void waitTask(const std::string& task, int maximumTicks = 8640) {
        auto grid = engine.grid();
        const auto speed = eval("MAIN.$grid.timeSpeed").toFloat();
        const auto clock = eval("MAIN.$mainClock.speed").toFloat();
        REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = " + std::to_string(speed * 10) + "; MAIN.$mainClock.speed = " + std::to_string(clock * 10) + ";"));
        for (int tick = 0; tick < maximumTicks && !completed(task); ++tick) {
            engine.update(0.25);
            if (tick % 20 == 0) {
                REQUIRE(engine.grid() == grid);
                if (eval("MAIN.$playerData.$scenarioData.$money").toInt() < 500000) fund(1500000, false);
            }
            if (tick % 300 == 0) {
                const auto goal = eval("$validationGoal").map();
                if (task == "s09_task01" || task == "s12_task01")
                    std::fprintf(stderr, "financial accounts: %s\n", script::toSource(eval("[MAIN.$gameData.$monthlyTicketProfit, MAIN.$gameData.$vMaintenanceExpenses, MAIN.$gameData.$sMaintenanceExpenses, MAIN.$gameData.$wageExpenses, MAIN.$gameData.$energyExpenses, MAIN.$gameData.$loanExpenses]")).c_str());
                std::fprintf(stderr, "%s: tick %d, arrived %lld, coverage %.1f%%, monthly operating profit %lld\n", task.c_str(), tick,
                    static_cast<long long>(goal && goal->find("arrived") ? goal->at("arrived").toInt() : 0),
                    eval("MAIN.$gameData.$serviceCoverage").toFloat(),
                    static_cast<long long>(eval("MAIN.$gameData.$totalMonthlyProfit - MAIN.$gameData.$salesIncome - MAIN.$gameData.$purchaseExpenses").toInt()));
            }
        }
        CHECK(completed(task));
        REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = " + std::to_string(speed) + "; MAIN.$mainClock.speed = " + std::to_string(clock) + ";"));
        for (const auto& error : engine.interpreter().errors()) FAIL_CHECK(error);
    }
};
}

TEST_SUITE("installation") {
TEST_CASE("global passenger campaign goals complete through original arrival events") {
    auto* vfs = campaignFiles();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{2, "s02_task14"}, {4, "s04_task07"}, {7, "s07_task07"}, {10, "s10_task17"}}) {
        SUBCASE(task) {
            RemainingCampaign fixture(*vfs, scenario);
            const auto goal = fixture.offer(task);
            if (const auto* minimum = goal->find("minCondition")) fixture.retireWorn(static_cast<float>(minimum->toFloat()));
            fixture.fares(200);
            if (std::string(task) == "s10_task17") fixture.advertise();
            fixture.commuters();
            fixture.waitTask(task);
        }
    }
}
static void monthlyProfitGoals(std::string_view settings) {
    auto* vfs = campaignFiles();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{9, "s09_task01"}, {12, "s12_task01"}}) {
        SUBCASE(task) {
            RemainingCampaign fixture(*vfs, scenario, settings);
            fixture.offer(task);
            const bool inherited = std::string(task) == "s09_task01";
            fixture.retireWorn(1.01f); // Sell through the original panel.
            fixture.fares(inherited ? 1600 : 2000);
            REQUIRE(fixture.engine.act("run:MAIN.$hqpanel.selectTab(3);"));
            for (int type = 0; type < 4; ++type)
                REQUIRE(fixture.engine.act("run:MAIN.$hqpanel.$tabs[3].changeWageLevel(" + std::to_string(type) + ", 100);"));
            const int care = inherited ? 50 : 10;
            for (int type = 0; type < 5; ++type)
                REQUIRE(fixture.engine.act("run:MAIN.$hqpanel.$tabs[3].changeMaintenanceLevel(" + std::to_string(type) + ", " + std::to_string(care) + "); MAIN.$hqpanel.$tabs[3].changeMaintenanceLevel2(" + std::to_string(type) + ", 10);"));
            if (inherited) fixture.coverageNetwork(true);
            else fixture.commuters(12, false, true, 800);
            fixture.waitTask(task, 2400);
        }
    }
}
TEST_CASE("monthly operating profit campaign goals use actual ticket income and expenses") {
    monthlyProfitGoals({});
}

TEST_CASE("realistic economy campaign profit goals with the simulation options enabled") {
    monthlyProfitGoals("$realisticEconomy = true;\n$realisticWear = true;\n$realisticCapacity = true;\n"
                       "$realisticCity = true;\n$allDoors = true;\n$realisticTime = true;\n$servicesTraffic = true;\n");
}

TEST_CASE("campaign coverage goals follow actual monthly journey statistics") {
    auto* vfs = campaignFiles();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{4, "s04_task01"}, {7, "s07_task01"}, {8, "s08_task09"}, {10, "s10_task15"}}) {
        SUBCASE(task) {
            RemainingCampaign fixture(*vfs, scenario);
            const auto goal = fixture.offer(task);
            if (std::string(task) == "s08_task09") fixture.extraTramStops(goal);
            fixture.fares(200);
            fixture.coverageNetwork();
            fixture.waitTask(task, 2400);
        }
    }
}
TEST_CASE("remaining tram campaign objectives use legal continuous tracks") {
    auto* vfs = campaignFiles();
    if (!vfs) return;
    for (const auto& [scenario, task] : {std::pair{2, "s02_task07"}, {12, "s12_task05"}, {1, "s01_task03"}}) {
        SUBCASE(task) {
            RemainingCampaign fixture(*vfs, scenario);
            const auto goal = fixture.offer(task);
            fixture.fares(200);
            fixture.tramDestinations(goal, std::string(task) == "s01_task03");
            fixture.waitTask(task, 2400);
        }
    }
}
TEST_CASE("boat and helicopter campaign goals require actual arrivals using their mode") {
    auto* vfs = campaignFiles();
    if (!vfs) return;
    for (const auto& [scenario, task, mode] : {std::tuple{2, "s02_task04", 3}, {12, "s12_task07", 4}}) {
        SUBCASE(task) {
            RemainingCampaign fixture(*vfs, scenario);
            const auto goal = fixture.offer(task);
            fixture.fares(200);
            fixture.passengerPorts(mode, static_cast<int>(goal->at(mode == 3 ? "targetLineNumber" : "lineNumber").toInt()));
            fixture.waitTask(task, 4800);
        }
    }
}
TEST_CASE("Amsterdam boat interchanges complete through operating connecting lines") {
    auto* vfs = campaignFiles();
    if (!vfs) return;
    RemainingCampaign fixture(*vfs, 2);
    const auto goal = fixture.offer("s02_task05");
    fixture.service(3, 1);
    const auto boat = std::dynamic_pointer_cast<ui::GridLine>(fixture.eval("$validationService").object());
    REQUIRE(boat);
    auto& sim = *fixture.engine.grid()->simulation();
    const auto stops = sim.transit().line(boat->id)->stops;
    for (const auto site : stops) {
        const auto point = sim.transit().sites()[site].position;
        if (!fixture.roadSites({point}).empty()) {
            fixture.bus({point}, static_cast<int>(goal->at("targetNumber").toInt()));
            break;
        }
    }
    fixture.run(6);
    CHECK(fixture.completed("s02_task05"));
    for (const auto& error : fixture.engine.interpreter().errors()) FAIL_CHECK(error);
}
}
