// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/LinePanel.h"

#include "app/CompanyPanel.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace ocim {
namespace {

constexpr float kSnap = 25; // metres from the mouse to a place for a stop

ImU32 lineColor(std::uint32_t id, int alpha = 220) {
    constexpr ImU32 kColors[] = {IM_COL32(64, 160, 255, 0), IM_COL32(255, 96, 64, 0), IM_COL32(64, 220, 64, 0), IM_COL32(255, 220, 64, 0), IM_COL32(220, 90, 255, 0), IM_COL32(64, 220, 220, 0)};
    return kColors[id % 6] | static_cast<ImU32>(alpha) << IM_COL32_A_SHIFT;
}

/// Screen position of a point in front of the camera.
struct Projector {
    Mat4 matrix;
    float width, height;
    bool operator()(Vec3 p, ImVec2& out) const {
        const auto& m = matrix.m;
        const float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        if (w < 0.5f) return false;
        out.x = ((m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) / w * 0.5f + 0.5f) * width;
        out.y = (0.5f - (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) / w * 0.5f) * height;
        return out.x > -2 * width && out.x < 3 * width && out.y > -2 * height && out.y < 3 * height;
    }
};

Vec3 stopMarker(const City& city, const RoadNetwork::StopSite& site) {
    Vec3 p = site.position;
    // Show underground platforms on the surface so they remain selectable.
    p.y = std::max(p.y, city.groundHeight(p.x, p.z)) + 2;
    return p;
}

std::uint32_t pickStop(const Simulation& sim, const City& city, const Camera& camera, float width, float height, Vec2 mouse, int way) {
    if (width <= 0 || height <= 0) return Transit::kNone;
    const auto& transit = sim.transit();
    const Projector project{camera.viewProjection(width / height), width, height};
    float nearest = 18.0f;
    std::uint32_t picked = Transit::kNone;
    for (std::uint32_t i = 0; i < transit.sites().size(); ++i) {
        const auto& site = transit.sites()[i];
        if (!transit.stops()[i].built || site.removed || site.way != way) continue;
        ImVec2 at;
        if (!project(stopMarker(city, site), at)) continue;
        const float distance = std::hypot(at.x - mouse.x, at.y - mouse.y);
        if (distance < nearest) {
            nearest = distance;
            picked = i;
        }
    }
    if (picked == Transit::kNone && way < RoadNetwork::Metro)
        if (const auto ground = groundUnder(city, camera, width, height, mouse)) picked = transit.nearestSite(*ground, kSnap, way);
    return picked;
}

/// The build menu's metro stations (game.script): object, year they come.
struct MetroStation {
    const char* name;
    const char* label;
    int from;
    bool underground; ///< placed at the chosen underground level
};
constexpr MetroStation kMetroStations[] = {
    {"station_metrog0", "Ground station", 0, false},
    {"station_metrou0", "Underground station", 0, true},
    {"station_metroe0", "Elevated station", 1946, false},
    {"metro_subway_ground", "Ramp from underground to ground", 0, false},
};
/// The build menu's waterbus stop and heliport (game.script).
constexpr MetroStation kPorts[] = {
    {"dock", "Dock", 0, false},
    {"heliport", "Heliport", 1957, false},
};
constexpr MetroLayout::Kind kTrackKinds[] = {MetroLayout::Kind::Ground, MetroLayout::Kind::Subway, MetroLayout::Kind::Elevated};

} // namespace

std::optional<Vec3> groundUnder(const City& city, const Camera& camera, float width, float height, Vec2 mouse) {
    const Vec3 eye = camera.eye(), forward = normalize(camera.target - eye);
    const Vec3 right = normalize(cross(forward, {0, 1, 0})), up = cross(right, forward);
    const float t = std::tan(camera.fovY / 2);
    const Vec3 ray = normalize(forward + right * ((mouse.x / width * 2 - 1) * t * width / height) + up * ((1 - mouse.y / height * 2) * t));
    const float maxX = static_cast<float>(city.map.width) * city.map.cellSize, maxZ = static_cast<float>(city.map.depth) * city.map.cellSize;
    float step = 2;
    for (float d = 0; d < camera.farPlane; d += step) {
        const Vec3 p = eye + ray * d;
        const float above = p.y - city.groundHeight(p.x, p.z);
        if (above <= 0) return p.x < 0 || p.z < 0 || p.x > maxX || p.z > maxZ ? std::nullopt : std::optional(p);
        step = std::max(0.2f, above * 0.5f);
    }
    return {};
}

void LinePanel::draw(bool* open, Simulation& simulation, Camera& camera) {
    const Transit& transit = simulation.transit();
    const Transit::Line* selected = transit.line(line_);
    if (!selected) {
        line_ = Transit::kNone;
        building_ = false;
    }
    ImGui::SetNextWindowPos({ImGui::GetMainViewport()->Size.x - 12, 34}, ImGuiCond_FirstUseEver, {1, 0});
    ImGui::SetNextWindowSizeConstraints({350, 0}, {350, ImGui::GetMainViewport()->Size.y - 50});
    if (!ImGui::Begin("Lines", open, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    for (const Transit::Line& l : transit.lines()) {
        ImGui::PushID(static_cast<int>(l.id));
        ImGui::ColorButton("##color", ImGui::ColorConvertU32ToFloat4(lineColor(l.id, 255)), ImGuiColorEditFlags_NoTooltip, {14, 14});
        ImGui::SameLine();
        constexpr const char* kKinds[][2] = {{"Bus line ", " buses"}, {"Tram line ", " trams"}, {"Metro line ", " trains"},
                                             {"Boat line ", " boats"}, {"Helicopter line ", " helicopters"}};
        const auto& kind = kKinds[std::clamp(l.transport, 0, 4)];
        std::string text = kind[0] + std::to_string(l.id) + ": " + std::to_string(l.stops.size()) + " stops, " + std::to_string(l.vehicles.size()) + kind[1];
        if (!l.active) text += " (paused)";
        if (ImGui::Selectable(text.c_str(), l.id == line_)) {
            line_ = l.id;
            building_ = false;
        }
        ImGui::PopID();
    }
    if (ImGui::Button("New bus line")) {
        line_ = simulation.createLine(0);
        leaveTools();
        building_ = true;
    }
    ImGui::SameLine();
    const bool rails = std::any_of(transit.sites().begin(), transit.sites().end(), [](const auto& s) { return s.way == RoadNetwork::Tram && !s.removed; });
    ImGui::BeginDisabled(!rails);
    if (ImGui::Button("New tram line")) {
        line_ = simulation.createLine(1);
        leaveTools();
        building_ = true;
    }
    ImGui::EndDisabled();
    if (!rails) ImGui::SetItemTooltip("Lay tram rails first");
    ImGui::SameLine();
    const bool stations = std::any_of(transit.stops().begin(), transit.stops().end(), [&](const auto& s) {
        return s.built && transit.sites()[static_cast<std::size_t>(&s - transit.stops().data())].way == RoadNetwork::Metro;
    });
    ImGui::BeginDisabled(!stations);
    if (ImGui::Button("New metro line")) {
        line_ = simulation.createLine(2);
        leaveTools();
        building_ = true;
    }
    ImGui::EndDisabled();
    if (!stations) ImGui::SetItemTooltip("This map has no metro station");
    // Boats and helicopters: a line needs built docks or heliports.
    const auto has = [&](int way) {
        for (std::size_t i = 0; i < transit.stops().size(); ++i)
            if (transit.stops()[i].built && transit.sites()[i].way == way && !transit.sites()[i].removed) return true;
        return false;
    };
    const bool docks = has(RoadNetwork::Water), heliports = has(RoadNetwork::Air);
    ImGui::BeginDisabled(!docks);
    if (ImGui::Button("New boat line")) {
        line_ = simulation.createLine(3);
        leaveTools();
        building_ = true;
    }
    ImGui::EndDisabled();
    if (!docks) ImGui::SetItemTooltip("Build two docks first");
    ImGui::SameLine();
    ImGui::BeginDisabled(!heliports);
    if (ImGui::Button("New helicopter line")) {
        line_ = simulation.createLine(4);
        leaveTools();
        building_ = true;
    }
    ImGui::EndDisabled();
    if (!heliports) ImGui::SetItemTooltip("Build two heliports first");
    if (ImGui::Button(laying_ ? "Done" : "Lay tram rails")) {
        const bool lay = !laying_;
        leaveTools();
        laying_ = lay;
    }
    ImGui::SameLine();
    if (ImGui::Button(metro_ == MetroTool::Track ? "Done##track" : "Lay metro tracks")) {
        const bool lay = metro_ != MetroTool::Track;
        leaveTools();
        if (lay) metro_ = MetroTool::Track;
    }
    ImGui::SameLine();
    if (ImGui::Button(metro_ == MetroTool::Station ? "Done##station" : "Build a station")) {
        const bool build = metro_ != MetroTool::Station;
        leaveTools();
        if (build) metro_ = MetroTool::Station;
    }
    ImGui::SameLine();
    if (ImGui::Button(metro_ == MetroTool::Port ? "Done##port" : "Build a dock or heliport")) {
        const bool build = metro_ != MetroTool::Port;
        leaveTools();
        if (build) metro_ = MetroTool::Port;
    }
    if (metro_ != MetroTool::None) {
        const int year = simulation.company().date().year;
        bool underground = false;
        if (metro_ == MetroTool::Track) {
            constexpr const char* kTracks[] = {"Ground", "Underground", "Elevated"};
            for (int i = 0; i < 3; ++i) {
                if (i) ImGui::SameLine();
                if (ImGui::RadioButton(kTracks[i], track_ == i)) {
                    track_ = i;
                    metroPlanned_.reset();
                }
            }
            underground = track_ == 1;
            ImGui::TextWrapped("Click where the track starts, then where it ends. It turns by 45 degrees at most, climbs gently "
                               "and joins the tracks it meets at the same height. Escape drops the start.");
        } else if (metro_ == MetroTool::Port) {
            for (int i = 0; i < static_cast<int>(std::size(kPorts)); ++i) {
                if (i) ImGui::SameLine();
                ImGui::BeginDisabled(year < kPorts[i].from);
                if (ImGui::RadioButton(kPorts[i].label, port_ == i)) {
                    port_ = i;
                    metroPlanned_.reset();
                }
                ImGui::EndDisabled();
                if (year < kPorts[i].from) ImGui::SetItemTooltip("From %d", kPorts[i].from);
            }
            if (year < kPorts[port_].from) port_ = 0;
            ImGui::TextWrapped(port_ == 0 ? "Click on the shore: the platform goes out on the water, where it meets the waterways. R turns it."
                                          : "Click on flat land. R turns it.");
        } else {
            for (int i = 0; i < static_cast<int>(std::size(kMetroStations)); ++i) {
                const MetroStation& m = kMetroStations[i];
                ImGui::BeginDisabled(year < m.from);
                if (ImGui::RadioButton(m.label, station_ == i)) {
                    station_ = i;
                    metroPlanned_.reset();
                }
                ImGui::EndDisabled();
                if (year < m.from) ImGui::SetItemTooltip("From %d", m.from);
            }
            if (year < kMetroStations[station_].from) station_ = 0;
            underground = kMetroStations[station_].underground;
            ImGui::TextWrapped("Click where the station goes. R turns it.");
        }
        if (underground) {
            ImGui::Text("Level");
            for (int i = 0; i < 3; ++i) {
                ImGui::SameLine();
                if (ImGui::RadioButton(std::to_string(i + 1).c_str(), level_ == i)) {
                    level_ = i;
                    metroPlanned_.reset();
                }
            }
        }
        if (metroPlanned_) {
            if (metroPlan_.refusal.empty())
                ImGui::Text("%zu items, %s", metroPlan_.pieces.size(), formatMoney(metroCost_).c_str());
            else
                ImGui::TextColored({1, 0.5f, 0.3f, 1}, "%s", metroPlan_.refusal.c_str());
        }
        if (!simulation.refusal().empty()) ImGui::TextColored({1, 0.5f, 0.3f, 1}, "%s", simulation.refusal().c_str());
    }
    if (laying_) {
        ImGui::TextWrapped("Click on a road where the rails start, then where they end: they follow the roads. Trams do not turn round at "
                           "the end of the rails: lay loops.");
        if (railStart_ && planned_) {
            if (plan_.refusal.empty())
                ImGui::Text("%zu pieces, %s", plan_.changes.size(), formatMoney(simulation.railsPrice(plan_)).c_str());
            else
                ImGui::TextColored({1, 0.5f, 0.3f, 1}, "%s", plan_.refusal.c_str());
        }
        if (!simulation.refusal().empty()) ImGui::TextColored({1, 0.5f, 0.3f, 1}, "%s", simulation.refusal().c_str());
    }
    selected = transit.line(line_);
    if (!selected) {
        if (transit.lines().empty()) ImGui::TextWrapped("Create a line, then click on streets to add stops.");
        ImGui::End();
        return;
    }

    ImGui::SeparatorText(("Line " + std::to_string(line_)).c_str());
    if (ImGui::Button(building_ ? "Done" : "Add stops")) {
        const bool add = !building_;
        leaveTools();
        building_ = add;
    }
    ImGui::SameLine();
    if (ImGui::Button(selected->active ? "Pause" : "Run")) simulation.setLineActive(line_, !selected->active);
    ImGui::SameLine();
    if (ImGui::Button("Delete line")) {
        while (!transit.line(line_)->stops.empty()) simulation.removeStop(line_, 0);
        simulation.removeLine(line_);
        ImGui::End();
        return;
    }
    if (building_ && selected->transport == RoadNetwork::Metro) {
        ImGui::TextWrapped("Click on a platform of a metro station. Trains stop on either side of its track and return to the first stop after the last one.");
    } else if (building_ && selected->transport == RoadNetwork::Water) {
        ImGui::TextWrapped("Click on a dock. Boats follow the waterways, which go one way by pairs of rows and columns, and return to the first stop after the last one.");
    } else if (building_ && selected->transport == RoadNetwork::Air) {
        ImGui::TextWrapped("Click on a heliport. Helicopters fly straight from one to the next, and return to the first stop after the last one.");
    } else if (building_) {
        ImGui::TextWrapped("Click on the side of a street. Vehicles stop in their own direction and return to the first stop after the last one.");
        constexpr const char* kLooks[] = {"Stop with sign", "Stop with shelter", "Luxury stop"};
        const int way = selected->transport;
        if (!simulation.stopOnSale(static_cast<std::uint8_t>(look_), way)) look_ = 0;
        const auto lookLabel = [&](int look) { return std::string(kLooks[look]) + ", " + formatMoney(simulation.stopPrice(static_cast<std::uint8_t>(look), way)); };
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##look", lookLabel(look_).c_str())) {
            for (int look = 0; look < Simulation::kStopLooks; ++look)
                if (simulation.stopOnSale(static_cast<std::uint8_t>(look), way) && ImGui::Selectable(lookLabel(look).c_str(), look == look_)) look_ = look;
            ImGui::EndCombo();
        }
    }
    if (!simulation.refusal().empty()) ImGui::TextColored({1, 0.5f, 0.3f, 1}, "%s", simulation.refusal().c_str());

    std::size_t remove = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < selected->stops.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton("x")) remove = i;
        ImGui::SetItemTooltip("Take this stop off the line. A stop that no line uses is pulled down, and half its price comes back.");
        ImGui::SameLine();
        const auto& stop = transit.stops()[selected->stops[i]];
        const auto waiting = std::count_if(stop.queue.begin(), stop.queue.end(), [&](const auto& w) { return w.line == line_; });
        if (ImGui::Selectable(("Stop " + std::to_string(i + 1) + ": " + std::to_string(waiting) + " waiting").c_str())) {
            camera.target = transit.sites()[selected->stops[i]].position;
            camera.distance = std::min(camera.distance, 120.0f);
        }
        if (i < selected->hops.size() && selected->hops[i].route.empty()) ImGui::TextColored({1, 0.5f, 0.3f, 1}, "   No way from here to the next stop");
        ImGui::PopID();
    }
    if (remove < selected->stops.size()) simulation.removeStop(line_, remove);

    ImGui::SeparatorText("Vehicles");
    const auto& types = transit.types();
    // Vehicles of the line's kind that are sold today.
    const auto usable = [&](std::uint16_t t) { return types[t].transport == selected->transport && simulation.onSale(t); };
    if (vehicle_ < 0 || !usable(static_cast<std::uint16_t>(vehicle_)))
        for (std::uint16_t t = 0; t < types.size(); ++t)
            if (usable(t)) vehicle_ = t;
    const auto label = [&](std::size_t t) {
        return types[t].title + ", " + std::to_string(types[t].capacity) + " places, " + formatMoney(simulation.vehiclePrice(static_cast<std::uint16_t>(t)));
    };
    if (vehicle_ >= 0 && usable(static_cast<std::uint16_t>(vehicle_))) {
        ImGui::SetNextItemWidth(-60);
        if (ImGui::BeginCombo("##vehicle", label(static_cast<std::size_t>(vehicle_)).c_str())) {
            for (std::uint16_t t = 0; t < types.size(); ++t)
                if (usable(t) && ImGui::Selectable(label(t).c_str(), t == vehicle_)) vehicle_ = t;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected->stops.size() < 2);
        if (ImGui::Button("Add")) simulation.addVehicle(line_, static_cast<std::uint16_t>(vehicle_));
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Buy to depot")) simulation.buyToDepot(static_cast<std::uint16_t>(vehicle_));
        if (selected->stops.size() < 2) ImGui::TextDisabled("A line needs two stops first.");
    }
    remove = static_cast<std::size_t>(-1);
    std::size_t park = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < selected->vehicles.size(); ++i) {
        const Transit::Vehicle& v = selected->vehicles[i];
        ImGui::PushID(static_cast<int>(1000 + i));
        if (ImGui::SmallButton("x")) remove = i;
        ImGui::SetItemTooltip("Sell this vehicle for %s", formatMoney(simulation.company().resale(types[v.type].price, v.condition)).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("D")) park = i;
        ImGui::SetItemTooltip("Take this vehicle off the line, to the depot");
        ImGui::SameLine();
        std::string text = types[v.type].title + ": " + std::to_string(v.aboard.size()) + "/" + std::to_string(types[v.type].capacity) + ", condition " +
                           std::to_string(static_cast<int>(v.condition * 100)) + " %, " + formatMoney(v.earnedLastMonth) + " last month";
        if (v.broken > 0) text += ", broken down: " + std::to_string(static_cast<int>(std::ceil(v.broken))) + " s to repair";
        else if (v.breakdowns > 0) text += ", " + std::to_string(v.breakdowns) + (v.breakdowns == 1 ? " breakdown" : " breakdowns");
        if (ImGui::Selectable(text.c_str()))
            if (const Traffic::Car* car = simulation.traffic().find(v.car)) {
                camera.target = simulation.network().position(car->path[car->at], car->s);
                camera.distance = std::min(camera.distance, 120.0f);
            }
        ImGui::PopID();
    }
    if (remove < selected->vehicles.size()) simulation.removeVehicle(line_, remove);
    else if (park < selected->vehicles.size()) simulation.park(line_, park);

    const auto& depot = transit.depot();
    if (!depot.empty()) {
        ImGui::SeparatorText("Depot");
        std::size_t sell = static_cast<std::size_t>(-1), send = sell;
        for (std::size_t i = 0; i < depot.size(); ++i) {
            const Transit::Vehicle& v = depot[i];
            ImGui::PushID(static_cast<int>(5000 + i));
            if (ImGui::SmallButton("x")) sell = i;
            ImGui::SetItemTooltip("Sell this vehicle for %s", formatMoney(simulation.company().resale(types[v.type].price, v.condition)).c_str());
            ImGui::SameLine();
            ImGui::BeginDisabled(selected->stops.size() < 2);
            if (ImGui::SmallButton("Use")) send = i;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Put this vehicle on the line");
            ImGui::SameLine();
            ImGui::Text("%s, condition %d %%", types[v.type].title.c_str(), static_cast<int>(v.condition * 100));
            ImGui::PopID();
        }
        if (sell < depot.size()) simulation.sellFromDepot(sell);
        else if (send < depot.size()) simulation.dispatch(send, line_);
        ImGui::TextDisabled("Vehicles in the depot cost nothing and do not wear.");
    }
    ImGui::Text("%zu passengers so far", selected->carried);
    if (selected->carried) ImGui::Text("%.0f s of waiting on average", selected->waited / static_cast<double>(selected->carried));
    ImGui::End();
}

void LinePanel::drawOverlay(const Simulation& simulation, const City& city, const Camera& camera, float width, float height, Vec2 mouse, bool mouseFree) {
    hovered_ = Transit::kNone;
    const Transit& transit = simulation.transit();
    if (width <= 0 || height <= 0) return;
    ImDrawList* out = ImGui::GetBackgroundDrawList();
    const Projector project{camera.viewProjection(width / height), width, height};
    const auto shown = [&](Vec3 p) { return length(p - camera.eye()) < camera.farPlane; };

    for (const Transit::Line& l : transit.lines()) {
        const bool current = l.id == line_;
        std::vector<ImVec2> points;
        const auto flush = [&] {
            if (points.size() > 1) out->AddPolyline(points.data(), static_cast<int>(points.size()), lineColor(l.id, current ? 220 : 110), 0, current ? 5.0f : 3.0f);
            points.clear();
        };
        for (const Transit::Hop& h : l.hops)
            for (const std::uint32_t s : h.route) {
                const Vec3 p = simulation.network().segments()[s].to + Vec3{0, 0.3f, 0};
                ImVec2 at;
                if (shown(p) && project(p, at)) points.push_back(at);
                else flush();
            }
        flush();
        for (std::size_t i = 0; i < l.stops.size(); ++i) {
            const Vec3 p = transit.sites()[l.stops[i]].position + Vec3{0, 5, 0};
            ImVec2 at;
            if (!shown(p) || !project(p, at)) continue;
            const std::string number = std::to_string(i + 1);
            const ImVec2 size = ImGui::CalcTextSize(number.c_str());
            out->AddCircleFilled(at, 11, lineColor(l.id, current ? 255 : 150));
            out->AddText({at.x - size.x / 2, at.y - size.y / 2}, IM_COL32(0, 0, 0, 255), number.c_str());
        }
    }
    if (laying_) {
        ground_ = mouseFree ? groundUnder(city, camera, width, height, mouse) : std::nullopt;
        ImVec2 at;
        if (railStart_ && project(*railStart_, at)) out->AddCircle(at, 10, IM_COL32(255, 220, 80, 255), 0, 3);
        if (!railStart_ || !ground_) return;
        // Plans again only when the mouse has moved a little.
        if (!planned_ || std::hypot(planned_->x - ground_->x, planned_->z - ground_->z) > 4) {
            plan_ = simulation.planRails(*railStart_, *ground_);
            planned_ = ground_;
        }
        std::vector<ImVec2> points;
        for (const Vec3& p : plan_.way)
            if (project(p + Vec3{0, 0.5f, 0}, at)) points.push_back(at);
        const ImU32 color = plan_.refusal.empty() ? IM_COL32(255, 220, 80, 230) : IM_COL32(255, 90, 60, 230);
        if (points.size() > 1) out->AddPolyline(points.data(), static_cast<int>(points.size()), color, 0, 5.0f);
        if (project(*ground_, at)) out->AddCircle(at, 10, color, 0, 3);
        return;
    }
    if (metro_ != MetroTool::None) {
        ground_ = mouseFree ? groundUnder(city, camera, width, height, mouse) : std::nullopt;
        ImVec2 at;
        if (metroStart_ && project(*metroStart_, at)) out->AddCircle(at, 10, IM_COL32(255, 220, 80, 255), 0, 3);
        if (!ground_ || (metro_ == MetroTool::Track && !metroStart_)) return;
        if (!metroPlanned_ || std::hypot(metroPlanned_->x - ground_->x, metroPlanned_->z - ground_->z) > 2) {
            const int level = MetroLayout::kLevels[static_cast<std::size_t>(level_)];
            metroPlan_ = metro_ == MetroTool::Track ? simulation.planMetro(*metroStart_, *ground_, kTrackKinds[track_], level)
                         : simulation.planStation(metro_ == MetroTool::Port ? kPorts[port_].name : kMetroStations[station_].name, *ground_, turn_, level);
            metroCost_ = simulation.metroPrice(metroPlan_);
            metroPlanned_ = ground_;
        }
        const ImU32 color = metroPlan_.refusal.empty() ? IM_COL32(255, 220, 80, 230) : IM_COL32(255, 90, 60, 230);
        // Tracks: their nodes. Underground ones are drawn on the ground above.
        std::vector<ImVec2> points;
        for (Vec3 p : metroPlan_.way) {
            p.y = std::max(p.y, city.groundHeight(p.x, p.z)) + 0.5f;
            if (project(p, at)) points.push_back(at);
        }
        if (points.size() > 1) out->AddPolyline(points.data(), static_cast<int>(points.size()), color, 0, 5.0f);
        // Stations: the outline of what they bring.
        const float cs = city.map.cellSize;
        for (const MetroLayout::Piece& piece : metroPlan_.pieces) {
            if ((piece.parent != MetroLayout::kNone && metro_ != MetroTool::Port) || !piece.def) continue;
            const bool across = piece.rotation % 2;
            const float x0 = static_cast<float>(piece.x) * cs, z0 = static_cast<float>(piece.z) * cs;
            const float x1 = x0 + static_cast<float>(across ? piece.def->length : piece.def->width) * cs;
            const float z1 = z0 + static_cast<float>(across ? piece.def->width : piece.def->length) * cs;
            const Vec3 corners[] = {{x0, 0, z0}, {x1, 0, z0}, {x1, 0, z1}, {x0, 0, z1}};
            std::vector<ImVec2> outline;
            for (Vec3 c : corners) {
                c.y = city.groundHeight(c.x, c.z) + 0.5f;
                if (project(c, at)) outline.push_back(at);
            }
            if (outline.size() == 4) out->AddPolyline(outline.data(), 4, color, ImDrawFlags_Closed, 3.0f);
        }
        if (project(*ground_, at)) out->AddCircle(at, 10, color, 0, 3);
        return;
    }
    if (!building_) return;
    const Transit::Line* editing = transit.line(line_);
    const int way = editing ? editing->transport : 0;
    if (mouseFree) hovered_ = pickStop(simulation, city, camera, width, height, mouse, way);
    for (std::uint32_t i = 0; i < transit.sites().size(); ++i) {
        if (i != hovered_ && !transit.stops()[i].built) continue;
        const auto& site = transit.sites()[i];
        if (site.removed || site.way != way) continue;
        const Vec3 p = stopMarker(city, site);
        ImVec2 at, end;
        if (!project(p, at) || at.x < 0 || at.x > width || at.y < 0 || at.y > height) continue;
        if (site.segment >= simulation.network().segments().size()) continue;
        if (!project(p + simulation.network().direction(site.segment, site.halt) * 5, end)) continue;
        const float dx = end.x - at.x, dy = end.y - at.y, length = std::hypot(dx, dy);
        if (length < 0.1f) continue;
        const float ux = dx / length, uy = dy / length;
        const ImU32 color = transit.stops()[i].built ? IM_COL32(120, 255, 150, 240) : IM_COL32(255, 220, 80, 210);
        const auto arrow = [&](float sign) {
            const ImVec2 tip{at.x + sign * ux * 12, at.y + sign * uy * 12};
            out->AddLine(at, tip, color, 3);
            out->AddTriangleFilled(tip, {tip.x - sign * ux * 7 - uy * 4, tip.y - sign * uy * 7 + ux * 4},
                                       {tip.x - sign * ux * 7 + uy * 4, tip.y - sign * uy * 7 - ux * 4}, color);
        };
        arrow(1);
        if (site.alternative != RoadNetwork::kNone) arrow(-1);
    }
    ImVec2 at;
    if (hovered_ == Transit::kNone || !project(stopMarker(city, transit.sites()[hovered_]), at)) return;
    const Transit::Line* l = transit.line(line_);
    const bool used = l && std::find(l->stops.begin(), l->stops.end(), hovered_) != l->stops.end();
    out->AddCircle(at, 14, used ? IM_COL32(255, 90, 60, 255) : IM_COL32(90, 255, 90, 255), 0, 3);
}

bool LinePanel::click(Simulation& simulation, const City& city, const Camera& camera, float width, float height, Vec2 mouse) {
    if (laying_) {
        if (!ground_) return false;
        // The next stretch starts where this one ends.
        if (!railStart_ || simulation.layRails(*railStart_, *ground_)) railStart_ = ground_;
        planned_.reset();
        return true;
    }
    if (metro_ != MetroTool::None) {
        if (!ground_) return false;
        if (metro_ == MetroTool::Track && !metroStart_) {
            metroStart_ = ground_;
        } else if (metroPlanned_ && simulation.buildMetro(metroPlan_) && metro_ == MetroTool::Track) {
            metroStart_ = ground_; // the next stretch starts where this one ends
        }
        metroPlanned_.reset();
        return true;
    }
    const Transit::Line* selected = simulation.transit().line(line_);
    if (!building_ || !selected) return false;
    hovered_ = pickStop(simulation, city, camera, width, height, mouse, selected->transport);
    if (hovered_ == Transit::kNone) return false;
    return simulation.addStop(line_, hovered_, static_cast<std::uint8_t>(look_));
}

std::optional<Agent> LinePanel::preview(const Simulation& simulation) const {
    if (!building_ || hovered_ == Transit::kNone || simulation.transit().stops()[hovered_].built) return {};
    return simulation.stopAgent(hovered_, static_cast<std::uint8_t>(look_));
}

} // namespace ocim
