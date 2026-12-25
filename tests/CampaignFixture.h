// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Synthetic.h"
#include "game/GraphicsSettings.h"
#include "script/Library.h"
#include "ui/Grid.h"
#include "ui/Scene.h"
#include "ui/UiEngine.h"
#include <doctest/doctest.h>
#include <algorithm>
#include <fstream>
#include <cstdio>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <regex>
#include <set>

namespace campaign {

class Fixture {
    synthetic::TempDir workspace_;
    int evaluations_ = 0;
    std::string source_;
    std::set<std::string> reported_;
public:
    ocim::ui::UiEngine engine;
    Fixture(ocim::Vfs& vfs, int scenario, std::string_view extraSettings = {}) : engine(vfs, workspace_.path) {
        const char* names[] = {"Berlin Foundations", "A Relic of the Golden Age", "Modernizing Vienna", "A City Divided",
            "The Heiress of Helsinki", "Vienna Goes Green", "Berlin Reunited", "High Living in Amsterdam",
            "Financial Crisis", "Helsinki Olympic Games", "Part with Petrol", "The Fair City"};
        auto settings = ocim::GraphicsSettings{}.writeTo(vfs.readText("metro/defaults/settings.script"));
        const std::string language = R"($language = "")";
        REQUIRE(settings.find(language) != std::string::npos);
        settings.replace(settings.find(language), language.size(), R"($language = "en_US")");
        std::ofstream(workspace_.path / "settings.script") << settings << "\n" << extraSettings;
        engine.start(1440, 900);
        run(12);
        char path[80];
        std::snprintf(path, sizeof path, "metro/scenarios/scenario%02d.scenario", scenario);
        source_ = vfs.readText(path);
        REQUIRE(engine.act("run:MAIN.$score.$scenariosUnlocked[\"" + std::string(path) + "\"] = 0;"));
        REQUIRE(engine.act("click:New game")); run(2);
        REQUIRE(engine.act("click:Scenarios")); run(3);
        REQUIRE(engine.act(std::string("click:") + names[scenario - 1]));
        REQUIRE(engine.act("click:START"));
        bool briefing = false;
        for (int i = 0; i < 120 && !briefing; ++i) { run(1); briefing = engine.act("click:Play"); }
        REQUIRE(briefing); run(3);
        REQUIRE(engine.act("click:START")); run(3);
    }
    void run(double seconds) { for (double t = 0; t < seconds; t += 1.0 / 30) engine.update(1.0 / 30); }
    ocim::script::Value eval(const std::string& expression) {
        return engine.interpreter().evaluate("return (" + expression + ");", "campaign-check#" + std::to_string(++evaluations_), nullptr);
    }
    bool completed(const std::string& task) {
        const bool done = eval("defined MAIN.$score.$completedTasks[\"" + task + "\"]").truthy();
        if (done && reported_.insert(task).second) std::fprintf(stderr, "campaign: %s completed\n", task.c_str());
        return done;
    }
    std::shared_ptr<ocim::script::Map> offer(const std::string& task, bool atOfferDate = false) {
        if (atOfferDate) {
            const std::regex scheduled(R"(if\s*\(\$date\s*==\s*(mkdate\([^)]*\))\)\s*MAIN\.\$scenario\.addThread\(this,\s*"start_)" + task + R"("\))");
            std::smatch date;
            REQUIRE(std::regex_search(source_, date, scheduled));
            if (eval("MAIN.$mainClock.date < " + date[1].str()).truthy()) {
                REQUIRE(engine.act("run:MAIN.$mainClock.date = " + date[1].str() + " - 1;")); run(3);
            }
        }
        REQUIRE_FALSE(completed(task));
        REQUIRE(engine.act("run:$knownTask = false; foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current[\"task\"] && current[\"task\"] == \"" + task + "\") $knownTask = true; } foreach (values MAIN.$gameData.$activeIcons) { if (defined current[\"task\"] && current[\"task\"] == \"" + task + "\") $knownTask = true; }"));
        if (!eval("$knownTask").truthy()) REQUIRE(engine.act("run:MAIN.$scenario.addThread(MAIN.$scenario.$scenario, \"start_" + task + "\");"));
        run(3);
        REQUIRE(engine.act("run:$ids = keys MAIN.$gameData.$activeIcons; foreach ($ids) { if (defined MAIN.$gameData.$activeIcons[current][\"task\"] && MAIN.$gameData.$activeIcons[current][\"task\"] == \"" + task + "\") MAIN.$scenario.petitionAccepted(current); }"));
        run(3);
        REQUIRE(engine.act("run:$validationGoal = null; foreach (values MAIN.$scenario.$scenario.$objectives) { if (defined current[\"task\"] && current[\"task\"] == \"" + task + "\") $validationGoal = current; }"));
        const auto goal = eval("$validationGoal").map();
        REQUIRE(goal);
        return goal;
    }
    void fund(ocim::Money target, bool required = true) {
        if (eval("MAIN.$playerData.$scenarioData.$money").toInt() >= target) return;
        REQUIRE(engine.act("run:MAIN.$hqpanel.selectTab(1);"));
        const auto banks = eval("#MAIN.$gameData.$availableBanks").toInt();
        for (std::int64_t bank = 0; bank < banks; ++bank) {
            const auto cash = eval("MAIN.$playerData.$scenarioData.$money").toInt();
            if (cash >= target || eval("#MAIN.$gameData.$loanPayments").toInt() >= 14) break;
            REQUIRE(engine.act("run:MAIN.$hqpanel.$tabs[1].selectBankItem(MAIN.$hqpanel.$tabs[1].$bankItems[" + std::to_string(bank) + "]);"));
            const auto amount = std::min(eval("MAIN.$hqpanel.$tabs[1].$slider.$max").toInt(), (target - cash + 24999) / 25000);
            if (amount <= 0) continue;
            REQUIRE(engine.act("run:MAIN.$ui.setSliderPos(MAIN.$hqpanel.$tabs[1].$slider, " + std::to_string(amount) + "); MAIN.$hqpanel.$tabs[1].takeLoan();"));
        }
        INFO("required funds " << target << ", available " << eval("MAIN.$playerData.$scenarioData.$money").toInt());
        if (required) REQUIRE(eval("MAIN.$playerData.$scenarioData.$money").toInt() >= target);
    }
    ocim::Money vehicleCost(std::uint16_t type) {
        const auto& vehicle = engine.grid()->simulation()->transit().types()[type];
        const auto name = ocim::script::toSource(ocim::script::Value(vehicle.name));
        return eval("MAIN.$economy.getPrice(int(MAIN.$grid.getGridObject(" + name + ").$price * MAIN.$gameData.$availableVehicles[" + name + "][\"priceMultiplier\"] / 100 * MAIN.$gameData.$vehiclePriceMultiplier[" + std::to_string(vehicle.transport) + "]))").toInt();
    }
    ocim::Money constructionCost(const ocim::MetroLayout::Plan& plan) {
        std::map<ocim::Money, ocim::Money> prices;
        ocim::Money total = 0;
        for (const auto raw : plan.prices) {
            const auto base = std::abs(raw);
            auto [entry, added] = prices.emplace(base, 0);
            if (added) entry->second = eval("MAIN.$economy.getPrice(" + std::to_string(base) + ")").toInt();
            total += raw < 0 ? -entry->second : entry->second;
        }
        return total;
    }
    ocim::Money stopCost(std::uint32_t site, std::uint8_t look) {
        const auto model = engine.grid()->simulation()->stopModel(site, look);
        return eval("MAIN.$economy.getPrice(MAIN.$grid.getGridObject(" + ocim::script::toSource(ocim::script::Value(model)) + ").$price)").toInt();
    }
    void pay(ocim::Money price) {
        if (price <= 0) return;
        fund(price);
        REQUIRE(eval("MAIN.$playerData.spendMoney(" + std::to_string(price) + ")").truthy());
    }
    std::vector<std::uint32_t> roadSites(const std::vector<ocim::Vec3>& points) {
        using namespace ocim;
        auto& sim = *engine.grid()->simulation();
        std::vector<std::uint32_t> sites;
        for (const auto point : points) {
            const auto site = sim.transit().nearestSite(point, Transit::catchment(0), RoadNetwork::Road);
            if (site == Transit::kNone) return {};
            if (std::find(sites.begin(), sites.end(), site) == sites.end()) sites.push_back(site);
        }
        if (sites.size() == 1) {
            const auto& first = sim.transit().sites()[sites.front()];
            for (std::uint32_t i = 0; i < sim.transit().sites().size(); ++i) {
                const auto& site = sim.transit().sites()[i];
                const auto distance = Transit::distance(first.position, site.position);
                if (site.removed || site.way != 0 || distance < 150 || distance > 800) continue;
                if (sim.network().route(first.segment, site.segment).empty() || sim.network().route(site.segment, first.segment).empty()) continue;
                sites.push_back(i); break;
            }
        }
        if (sites.size() < 2) return {};
        for (auto site : sites) {
            const auto first = sim.transit().sites()[sites.front()].segment, second = sim.transit().sites()[site].segment;
            if (first != second && (sim.network().route(first, second).empty() || sim.network().route(second, first).empty())) return {};
        }
        return sites;
    }
    void bus(const std::vector<ocim::Vec3>& points, int copies = 1, const std::string& model = "", int vehicles = 1, bool waitForMovement = true, bool frequent = false) {
        using namespace ocim;
        const auto grid = engine.grid();
        auto& sim = *grid->simulation();
        const auto sites = roadSites(points);
        REQUIRE(sites.size() >= 2);
        std::optional<std::uint16_t> type;
        for (std::uint16_t i = 0; i < sim.transit().types().size(); ++i) {
            const auto& candidate = sim.transit().types()[i];
            if (candidate.transport == 0 && sim.onSale(i) && (model.empty() || candidate.name == model) &&
                (!type || candidate.price < sim.transit().types()[*type].price)) type = i;
        }
        REQUIRE(type);
        Money price = vehicleCost(*type) * copies * vehicles;
        for (auto site : sites) if (!sim.transit().stops()[site].built) price += stopCost(site, 0);
        fund(price);
        for (auto site : sites) if (!sim.transit().stops()[site].built) {
            pay(stopCost(site, 0));
            REQUIRE(grid->buildStop(site, 0, "Campaign service"));
        }
        std::vector<std::uint32_t> made;
        for (int i = 0; i < copies; ++i) {
            const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_BUS)").object());
            REQUIRE(line);
            for (auto site : sites) REQUIRE(sim.transit().extend(line->id, site));
            REQUIRE(sim.transit().extend(line->id, sites.front()));
            engine.interpreter().globals["validationBusLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
            if (frequent) {
                float circuit = 0;
                for (const auto& hop : sim.transit().line(line->id)->hops) circuit += hop.seconds;
                vehicles = std::max(vehicles, static_cast<int>(std::ceil(circuit / (Transit::kMinPatience * 0.5f))));
                std::fprintf(stderr, "campaign bus: %d vehicles for a %.0f-second circuit\n", vehicles, static_cast<double>(circuit));
            }
            fund(vehicleCost(*type) * vehicles);
            for (int vehicle = 0; vehicle < vehicles; ++vehicle)
                REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + sim.transit().types()[*type].name + "\"; $bought = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($validationBusLine, $bought);"));
            REQUIRE(engine.act("run:MAIN.$linepanel.togglePauseLine($validationBusLine);"));
            REQUIRE(sim.transit().line(line->id)->active);
            made.push_back(line->id);
        }
        for (int interval = 0; waitForMovement && interval < 60; ++interval) {
            run(5);
            if (std::all_of(made.begin(), made.end(), [&](auto id) {
                const auto* line = sim.transit().line(id);
                return line->vehicles.size() == static_cast<std::size_t>(vehicles) &&
                    std::any_of(line->vehicles.begin(), line->vehicles.end(), [](const auto& vehicle) { return vehicle.metres > 1; });
            })) break;
        }
        if (!waitForMovement) run(5);
        for (auto id : made) {
            REQUIRE(sim.transit().line(id)->vehicles.size() == static_cast<std::size_t>(vehicles));
            if (waitForMovement) CHECK(std::any_of(sim.transit().line(id)->vehicles.begin(), sim.transit().line(id)->vehicles.end(),
                              [](const auto& vehicle) { return vehicle.metres > 1; }));
        }
    }
    void service(int mode, int copies, const std::string& model = "", std::optional<ocim::Vec3> focus = std::nullopt) {
        using namespace ocim;
        auto grid = engine.grid();
        auto& sim = *grid->simulation();
        std::vector<std::uint32_t> stops;
        for (const auto& line : sim.transit().lines())
            if (line.transport == mode && line.closed && line.stops.size() >= 2 &&
                (!focus || std::any_of(line.stops.begin(), line.stops.end(), [&](auto site) {
                    return Transit::distance(sim.transit().sites()[site].position, *focus) <= Transit::catchment(mode);
                }))) {
                stops = line.stops;
                if (stops.front() == stops.back()) stops.pop_back();
                if (stops.size() >= 2) break;
                stops.clear();
            }
        if (stops.empty() && mode == RoadNetwork::Tram) {
            std::vector<Vec3> junctions;
            for (const auto& site : sim.transit().sites())
                if (!site.removed && site.way == RoadNetwork::Road) junctions.push_back(site.position);
            for (const auto& place : grid->city()->placements)
                if (place.def->name.starts_with("road_") && place.def->name.find("junction") != std::string::npos) junctions.push_back(place.position);
            const auto centre = focus.value_or(grid->city()->center());
            std::sort(junctions.begin(), junctions.end(), [&](Vec3 a, Vec3 b) { return Transit::distance(a, centre) < Transit::distance(b, centre); });
            bool built = false;
            for (std::size_t a = 0; a < junctions.size() && a < 300 && !built; ++a)
                for (std::size_t b = a + 1; b < junctions.size() && b < 300 && !built; ++b) {
                    const auto from = junctions[a], to = junctions[b];
                    const float distance = Transit::distance(from, to);
                    const float dx = std::abs(from.x - to.x), dz = std::abs(from.z - to.z);
                    if ((dx > 0.5f && dz > 0.5f && std::abs(dx - dz) > 0.5f) || distance < 100 || distance > 250) continue;
                    if (focus && std::min(Transit::distance(from + (to - from) * 0.25f, *focus),
                                          Transit::distance(from + (to - from) * 0.75f, *focus)) > 75) continue;
                    const auto plan = sim.planRails(from, to);
                    if (!plan.refusal.empty() || plan.pieces.empty()) continue;
                    fund(constructionCost(plan) + sim.stopPrice(0, mode) * 2);
                    pay(constructionCost(plan));
                    REQUIRE(sim.buildMetro(plan));
                    grid->changed();
                    const auto first = sim.transit().nearestSite(from + (to - from) * 0.25f, 30, RoadNetwork::Tram);
                    const auto second = sim.transit().nearestSite(from + (to - from) * 0.75f, 30, RoadNetwork::Tram);
                    if (first == Transit::kNone || second == Transit::kNone || first == second) continue;
                    for (const auto site : {first, second}) if (!sim.transit().stops()[site].built) {
                        pay(stopCost(site, 0));
                        REQUIRE(grid->buildStop(site, 0, "Tram extension"));
                    }
                    stops = {first, second}; built = true;
                }
        }
        if (stops.empty() && mode == RoadNetwork::Tram && focus) {
            for (int ring = 0; ring <= 7 && stops.empty(); ++ring)
                for (int offset = 0; offset < 8 && stops.empty(); ++offset)
                    for (int direction = 0; direction < 4 && stops.empty(); ++direction) {
                        const float angle = static_cast<float>(offset) * 0.785398163f;
                        const Vec3 middle = *focus + Vec3{std::round(std::cos(angle)) * ring * 12.0f, 0,
                                                         std::round(std::sin(angle)) * ring * 12.0f};
                        const float heading = static_cast<float>(direction) * 0.785398163f;
                        const Vec3 along{std::round(std::cos(heading)) * 96, 0, std::round(std::sin(heading)) * 96};
                        const auto plan = sim.planRails(middle - along, middle + along);
                        if (!plan.refusal.empty() || plan.pieces.empty()) continue;
                        pay(constructionCost(plan));
                        REQUIRE(sim.buildMetro(plan));
                        grid->changed();
                        const auto first = sim.transit().nearestSite(*focus, Transit::catchment(mode), RoadNetwork::Tram);
                        const auto second = sim.transit().nearestSite(middle + along * 0.75f, 30, RoadNetwork::Tram);
                        if (first == Transit::kNone || second == Transit::kNone || first == second) continue;
                        for (const auto site : {first, second}) if (!sim.transit().stops()[site].built) {
                            pay(stopCost(site, 0));
                            REQUIRE(grid->buildStop(site, 0, "Tram service"));
                        }
                        stops = {first, second};
                    }
        }
        if (stops.empty() && mode >= RoadNetwork::Water) {
            const auto& city = *grid->city();
            const int width = static_cast<int>(city.map.width), depth = static_cast<int>(city.map.depth);
            std::vector<Vec3> built;
            const int desired = mode == RoadNetwork::Water ? 8 : 2;
            for (int z = 48; z < depth - 48 && static_cast<int>(built.size()) < desired; z += 8)
                for (int x = 48; x < width - 48 && static_cast<int>(built.size()) < desired; x += 4) {
                    const Vec3 at{static_cast<float>(x) * city.map.cellSize, 0, static_cast<float>(z) * city.map.cellSize};
                    if (city.map.cell(x, z).water() || std::any_of(built.begin(), built.end(), [&](Vec3 p) { return Transit::distance(p, at) < 400; })) continue;
                    if (mode == RoadNetwork::Water) {
                        bool shore = false;
                        for (int r = 0; r < 4; ++r) {
                            const int dx = r == 0 ? 1 : r == 2 ? -1 : 0, dz = r == 1 ? -1 : r == 3 ? 1 : 0;
                            shore |= city.map.cell(x + 8 * dx, z + 8 * dz).water();
                        }
                        if (!shore) continue;
                    }
                    for (int rotation = 0; rotation < 4; ++rotation) {
                        const auto plan = sim.planStation(mode == RoadNetwork::Water ? "dock" : "heliport", at, rotation);
                        if (!plan.refusal.empty() || plan.pieces.empty()) continue;
                        pay(constructionCost(plan));
                        REQUIRE(sim.buildMetro(plan));
                        built.push_back(at);
                        break;
                    }
                }
            grid->changed();
        }
        if (stops.empty()) {
            for (std::uint32_t a = 0; a < sim.transit().sites().size() && stops.empty(); ++a) {
                const auto& first = sim.transit().sites()[a];
                if (first.removed || first.way != mode || !sim.transit().stops()[a].built) continue;
                for (std::uint32_t b = a + 1; b < sim.transit().sites().size(); ++b) {
                    const auto& second = sim.transit().sites()[b];
                    if (second.removed || second.way != mode || !sim.transit().stops()[b].built || Transit::distance(first.position, second.position) < 200) continue;
                    if (!sim.network().route(first.segment, second.segment).empty() && !sim.network().route(second.segment, first.segment).empty()) { stops = {a, b}; break; }
                }
            }
        }
        REQUIRE(stops.size() >= 2);
        std::optional<std::uint16_t> type;
        for (std::uint16_t i = 0; i < sim.transit().types().size(); ++i) {
            const auto& candidate = sim.transit().types()[i];
            if (candidate.transport == mode && sim.onSale(i) && (model.empty() || candidate.name == model) &&
                (!type || candidate.price < sim.transit().types()[*type].price)) type = i;
        }
        REQUIRE(type);
        fund(vehicleCost(*type) * copies);
        std::vector<std::uint32_t> made;
        for (int i = 0; i < copies; ++i) {
            const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(" + std::to_string(mode) + ")").object());
            REQUIRE(line);
            for (const auto stop : stops) REQUIRE(sim.transit().extend(line->id, stop));
            REQUIRE(sim.transit().extend(line->id, stops.front()));
            engine.interpreter().globals["validationService"] = script::Value(std::static_pointer_cast<script::Object>(line));
            fund(vehicleCost(*type));
            REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + sim.transit().types()[*type].name + "\"; $bought = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($validationService, $bought); MAIN.$linepanel.togglePauseLine($validationService);"));
            made.push_back(line->id);
        }
        for (int tick = 0; tick < 60; ++tick) {
            run(5);
            if (std::all_of(made.begin(), made.end(), [&](auto id) {
                const auto* line = sim.transit().line(id);
                return line->active && line->vehicles.size() == 1 && line->vehicles.front().metres > 1;
            })) break;
        }
        for (const auto id : made) {
            REQUIRE(sim.transit().line(id)->active);
            REQUIRE(sim.transit().line(id)->vehicles.size() == 1);
            CHECK(sim.transit().line(id)->vehicles.front().metres > 1);
        }
    }
    void passengers(const std::string& task, const std::shared_ptr<ocim::script::Map>& goal) {
        using namespace ocim;
        const auto grid = engine.grid();
        auto& sim = *grid->simulation();
        std::vector<Vec3> route, targets;
        REQUIRE(engine.act("run:MAIN.$hqpanel.selectTab(3); MAIN.$hqpanel.$tabs[3].changeTicketPrice(0, 10); MAIN.$hqpanel.$tabs[3].changeTicketPrice(2, 10);"));
        CHECK(eval("MAIN.$gameData.$ticketPrices[0]").toInt() == 10);
        for (int i = 0; i < 10; ++i) {
            const auto* point = goal->find("pos" + std::to_string(i));
            if (!point) break;
            route.push_back(grid->toMap(ui::vectorOf(*point)));
        }
        for (int i = 0; i < 10; ++i) {
            const auto* point = goal->find("targetPos" + std::to_string(i));
            if (!point) break;
            targets.push_back(grid->toMap(ui::vectorOf(*point)));
        }
        REQUIRE_FALSE(targets.empty());
        const bool pair = goal->find("sourcePos0") != nullptr;
        if (route.size() == 1) {
            const auto hub = sim.transit().nearestSite(grid->city()->center(), 1000, RoadNetwork::Road);
            if (hub != Transit::kNone && Transit::distance(route.front(), sim.transit().sites()[hub].position) > 400)
                route.push_back(sim.transit().sites()[hub].position);
        }
        if (task == "s05_task07") metro(route);
        else if (!roadSites(route).empty()) bus(route, 1, "", pair ? 1 : 2, true, pair);
        else metro(route);
        std::set<std::uint32_t> homes;
        if (!pair && !completed(task)) {
            std::optional<std::uint16_t> type;
            for (std::uint16_t i = 0; i < sim.transit().types().size(); ++i)
                if (sim.transit().types()[i].transport == 0 && sim.onSale(i) &&
                    (!type || sim.transit().types()[i].price < sim.transit().types()[*type].price)) type = i;
            REQUIRE(type);
            fund(vehicleCost(*type) * 24 + sim.stopPrice(0, 0) * 26 + 2000000, false);
            const float radius = goal->find("radius") ? static_cast<float>(goal->at("radius").toFloat()) : 10;
            const auto& places = grid->city()->placements;
            for (std::uint32_t citizen = 0; citizen < sim.citizens().count() && homes.size() < 12; ++citizen) {
                const auto info = sim.citizens().info(citizen);
                if (info.home >= places.size() || info.work >= places.size()) continue;
                const Vec3 home = places[info.home].position, work = places[info.work].position;
                if (Transit::distance(home, work) < 300 || !std::any_of(targets.begin(), targets.end(), [&](Vec3 target) {
                    return Transit::distance(target, work) <= radius;
                })) continue;
                const auto sites = roadSites({home, work});
                if (sites.empty() || !homes.insert(sites.front()).second) continue;
                bus({home, work}, 1, "", 2, false);
                if (completed(task)) break;
            }
        }
        const auto clockSpeed = eval("MAIN.$mainClock.speed").toFloat();
        const auto gridSpeed = eval("MAIN.$grid.timeSpeed").toFloat();
        REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = " + std::to_string(gridSpeed * 10) + "; MAIN.$mainClock.speed = " + std::to_string(clockSpeed * 10) + ";"));
        bool done = completed(task);
        for (int tick = 0; tick < 8640 && !done; ++tick) {
            engine.update(0.25);
            REQUIRE(engine.grid() == grid);
            if (tick % 20 == 0) {
                done = completed(task);
                if (!done && eval("MAIN.$playerData.$scenarioData.$money").toInt() < 500000) fund(1500000, false);
            }
            if (tick % 300 == 0 && !done) {
                const auto& places = grid->city()->placements;
                const float radius = goal->find("radius") ? static_cast<float>(goal->at("radius").toFloat()) : 10;
                const auto* source = goal->find("sourcePos0");
                const Vec3 origin = source ? grid->toMap(ui::vectorOf(*source)) : Vec3{};
                unsigned demands = 0;
                std::vector<std::pair<Vec3, Vec3>> trips;
                for (std::uint32_t citizen = 0; citizen < sim.citizens().count(); ++citizen) {
                    const auto info = sim.citizens().info(citizen);
                    if (info.start >= places.size() || info.target >= places.size()) continue;
                    const auto from = places[info.start].position, to = places[info.target].position;
                    if (!std::any_of(targets.begin(), targets.end(), [&](Vec3 target) { return Transit::distance(to, target) <= radius; }) ||
                        (pair && Transit::distance(from, origin) > radius)) continue;
                    ++demands;
                    if (homes.size() + trips.size() >= 12 || Transit::distance(from, to) < 300) continue;
                    const auto sites = roadSites({from, to});
                    if (sites.empty() || !homes.insert(sites.front()).second) continue;
                    trips.emplace_back(from, to);
                }
                for (const auto& [from, to] : trips) {
                    if (completed(task)) break;
                    bus({from, to}, 1, "", pair ? 1 : 2, false, pair);
                }
                std::fprintf(stderr, "%s: %u matching live journeys\n", task.c_str(), demands);
            }
            if (tick % 300 == 0) {
                const auto* arrived = goal->find("arrived");
                std::fprintf(stderr, "%s: %lld/%lld arrivals, %zu commuter routes, tick %d\n", task.c_str(),
                    static_cast<long long>(arrived ? arrived->toInt() : 0), static_cast<long long>(goal->at("number").toInt()), homes.size(), tick);
            }
        }
        CHECK(completed(task));
        REQUIRE(engine.act("run:MAIN.$grid.timeSpeed = " + std::to_string(gridSpeed) + "; MAIN.$mainClock.speed = " + std::to_string(clockSpeed) + ";"));
    }
    void metro(std::vector<ocim::Vec3> points, const std::string& model = "") {
        using namespace ocim;
        const auto grid = engine.grid();
        REQUIRE(grid); REQUIRE(grid->simulation());
        auto& sim = *grid->simulation();
        const auto& city = *grid->city();
        if (points.size() == 1) {
            auto other = city.center();
            if (Transit::distance(other, points.front()) < 400)
                other = points.front() + Vec3{points.front().x < city.center().x ? 600.0f : -600.0f, 0, 0};
            points.push_back(other);
        }
        auto preview = sim.layout();
        constexpr int level = -4;
        const auto* station = city.catalog.find("station_metrou0");
        REQUIRE(station);
        std::vector<MetroLayout::Plan> plans;
        std::vector<std::vector<Vec3>> ends;
        std::vector<Vec3> platforms;
        for (const auto point : points) {
            MetroLayout::Plan chosen;
            Vec3 platform;
            bool found = false;
            for (int radius = 0; radius <= 120 && !found; radius += 12)
                for (int dx = -radius; dx <= radius && !found; dx += 12)
                    for (int dz = -radius; dz <= radius && !found; dz += 12) {
                        if (std::max(std::abs(dx), std::abs(dz)) != radius) continue;
                        for (int rotation = 0; rotation < 4 && !found; ++rotation) {
                            const auto [x, z] = MetroLayout::stationCorner(*station, point + Vec3{static_cast<float>(dx), 0, static_cast<float>(dz)}, rotation, city.map.cellSize);
                            auto plan = preview.planStation(*station, x, z, rotation, level);
                            if (!plan.refusal.empty() || plan.pieces.empty()) continue;
                            for (const auto& piece : plan.pieces)
                                if (piece.def->stop && Transit::distance(preview.place(piece).position, point) <= Transit::catchment(2)) {
                                    platform = preview.place(piece).position; found = true; break;
                                }
                            if (found) chosen = std::move(plan);
                        }
                    }
            INFO("station near " << point.x << "," << point.z);
            REQUIRE(found);
            std::vector<Vec3> entrances;
            for (const auto& piece : chosen.pieces)
                if (piece.def->name == "metro_subway_deadend") {
                    const auto [x, z] = MetroLayout::nodeOf(*piece.def, piece.rotation, piece.x, piece.z);
                    entrances.push_back({(static_cast<float>(x) + 2) * city.map.cellSize, 0, (static_cast<float>(z) + 2) * city.map.cellSize});
                }
            REQUIRE(entrances.size() >= 2);
            preview.apply(chosen); plans.push_back(std::move(chosen));
            ends.push_back(std::move(entrances)); platforms.push_back(platform);
        }
        for (std::size_t i = 1; i < ends.size(); ++i) {
            MetroLayout::Plan best;
            Money price = std::numeric_limits<Money>::max();
            std::string refusals;
            std::vector<std::pair<Vec3, Vec3>> pairs;
            for (const auto from : ends[i - 1]) for (const auto to : ends[i]) {
                pairs.emplace_back(from, to);
                auto plan = preview.plan(from, to, MetroLayout::Kind::Subway, level);
                refusals += std::to_string(from.x) + "," + std::to_string(from.z) + " -> " + std::to_string(to.x) + "," + std::to_string(to.z) + ": " + plan.refusal + "\n";
                if (!plan.refusal.empty() || plan.pieces.empty()) continue;
                if (const auto cost = constructionCost(plan); cost < price) { price = cost; best = std::move(plan); }
            }
            std::vector<MetroLayout::Plan> connection;
            if (price != std::numeric_limits<Money>::max()) connection.push_back(std::move(best));
            else {
                std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) {
                    return Transit::distance(a.first, a.second) < Transit::distance(b.first, b.second);
                });
                for (const auto& [from, to] : pairs) {
                    if (!connection.empty()) break;
                    const Vec3 middle = (from + to) * 0.5f;
                    std::vector<Vec3> vias{middle, {from.x, 0, to.z}, {to.x, 0, from.z}};
                    for (int ring = 1; ring <= 20; ++ring)
                        for (int side = 0; side < 8; ++side) {
                            const float angle = static_cast<float>(side) * 0.785398163f;
                            vias.push_back(middle + Vec3{std::round(std::cos(angle)) * static_cast<float>(ring * 12), 0,
                                std::round(std::sin(angle)) * static_cast<float>(ring * 12)});
                        }
                    for (const auto via : vias) {
                            if (!connection.empty()) break;
                            auto first = preview.plan(from, via, MetroLayout::Kind::Subway, level);
                            if (!first.refusal.empty() || first.pieces.empty()) continue;
                            auto staged = preview;
                            staged.apply(first);
                            auto second = staged.plan(via, to, MetroLayout::Kind::Subway, level);
                            if (!second.refusal.empty() || second.pieces.empty()) continue;
                            connection.push_back(std::move(first)); connection.push_back(std::move(second));
                        }
                }
            }
            INFO(refusals);
            REQUIRE_FALSE(connection.empty());
            for (auto& part : connection) { preview.apply(part); plans.push_back(std::move(part)); }
        }
        std::optional<std::uint16_t> train;
        const auto& types = sim.transit().types();
        for (std::uint16_t i = 0; i < types.size(); ++i)
            if (types[i].transport == 2 && sim.onSale(i) && (model.empty() || types[i].name == model) &&
                (!train || types[i].price < types[*train].price)) train = i;
        REQUIRE(train);
        Money cost = vehicleCost(*train);
        for (const auto& plan : plans) cost += constructionCost(plan);
        fund(cost);
        for (const auto& plan : plans) {
            pay(constructionCost(plan));
            REQUIRE(sim.buildMetro(plan));
        }
        grid->changed();
        const auto line = std::dynamic_pointer_cast<ui::GridLine>(eval("MAIN.$linepanel.createLine(TRANSPORTLINE_METRO)").object());
        REQUIRE(line);
        for (const auto platform : platforms) {
            const auto site = sim.transit().nearestSite(platform, 2, RoadNetwork::Metro);
            REQUIRE(site != Transit::kNone);
            REQUIRE(sim.transit().extend(line->id, site));
        }
        REQUIRE(sim.transit().extend(line->id, sim.transit().nearestSite(platforms.front(), 2, RoadNetwork::Metro)));
        engine.interpreter().globals["validationLine"] = script::Value(std::static_pointer_cast<script::Object>(line));
        fund(vehicleCost(*train));
        REQUIRE(engine.act("run:MAIN.$vehiclepanel.$selectedObject = \"" + types[*train].name + "\"; $bought = MAIN.$vehiclepanel.purchaseVehicle(); MAIN.$linepanel.createBus($validationLine, $bought); MAIN.$linepanel.togglePauseLine($validationLine);"));
        REQUIRE(sim.transit().line(line->id)->active);
        run(30);
        REQUIRE(sim.transit().line(line->id)->vehicles.size() == 1);
        CHECK(sim.transit().line(line->id)->vehicles.front().metres > 1);
    }
};
}
