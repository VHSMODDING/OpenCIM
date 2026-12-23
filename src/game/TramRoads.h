// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>
#include <utility>

namespace ocim {
class Vfs;
// Road model variations; deliberately separate from crossings and monorails.
inline constexpr int kGrassTramRoad = 20;
inline constexpr int kLeftTramStreet = 21;
inline constexpr int kRightTramStreet = 22;
inline constexpr int kPickTramSide = 23; // UI only, resolved to a street profile before building
inline bool isTramRoad(int variation) { return variation >= kGrassTramRoad && variation <= kRightTramStreet; }
inline bool isOneWayTramRoad(int variation) { return variation == kLeftTramStreet || variation == kRightTramStreet; }
inline bool tramRoadReversed(std::string_view name) { return name.find("_reverse") != std::string_view::npos; }
inline bool tramRoadAlternate(std::string_view name) {
    return name.find("_ports") != std::string_view::npos || tramRoadReversed(name) || name.ends_with("_entry") || name.ends_with("_exit") || name.ends_with("_both") || name.find("_adapt") != std::string_view::npos;
}
inline std::string tramRoadWithoutAdapter(std::string name) {
    if (auto pos = name.rfind("_ports"); pos != std::string::npos) name.resize(pos);
    if (name.size() >= 7 && name.substr(name.size()-7, 6) == "_adapt") name.resize(name.size()-7);
    for (std::string_view suffix : {"_entry", "_exit", "_both"})
        if (name.ends_with(suffix)) name.resize(name.size() - suffix.size());
    return name;
}
inline std::string tramRoadAdapterSuffix(int entry, int exit) {
    if (entry > 1 || exit > 1) return "_adapt" + std::to_string(entry + 3*exit);
    return entry && exit ? "_both" : entry ? "_entry" : exit ? "_exit" : "";
}
inline std::pair<int, int> tramRoadAdapter(std::string_view name) {
    if (name.size() >= 7 && name.substr(name.size()-7, 6) == "_adapt") {
        const int n = name.back()-'0';
        return {n%3, n/3};
    }
    return {name.ends_with("_entry") || name.ends_with("_both"), name.ends_with("_exit") || name.ends_with("_both")};
}

/// Derive meshes and scripts from the installed templates, in memory. Keeps
/// their footprints, slopes, junction keys and materials without shipping
/// another copy of the game's assets.
void mountTramRoads(Vfs& vfs);
}
