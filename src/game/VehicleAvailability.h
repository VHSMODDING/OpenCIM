// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace ocim {
/// These add-ons register modern vehicles with the default 1920 date.
/// Use the same release years for the native catalogue and the script UI.
inline std::string correctVehicleAvailability(std::string_view path, std::string script) {
    constexpr struct {
        std::string_view path, name;
        int year;
    } releases[] = {
        {"addons/paris/scripts/environment.script", "xparis-tram02", 1980},
        {"addons/paris/scripts/environment.script", "xparis-metro02", 1969}, // MF-69
        {"addons/stpetersburg/scripts/environment.script", "xstpetersburg-metro01", 2003}, // Russisch 741
    };
    constexpr std::string_view date = "mkdate(1,1,1920)";
    for (const auto& release : releases) {
        if (path != release.path) continue;
        const auto at = script.find("loadPlayerVehicle(\"" + std::string(release.name) + "\"");
        if (at == std::string::npos) continue;
        const auto from = script.find("mkdate(", at);
        if (from < script.find(';', at) && script.compare(from, date.size(), date) == 0)
            script.replace(from, date.size(), "mkdate(1,1," + std::to_string(release.year) + ")");
    }
    // Old saves carry their own catalogue. During checkExtraVehicles only
    // update the default start date, preserving purchases and scenario rules.
    if (path == "metro/scripts/player.script") {
        constexpr std::string_view anchor = "MAIN.$gameData.$availableVehicles[current] = $vehicles[current];";
        const auto at = script.find(anchor);
        if (at == std::string::npos) return script;
        std::string names;
        for (const auto& release : releases) {
            if (!names.empty()) names += " || ";
            names += "current == \"" + std::string(release.name) + "\"";
        }
        script.insert(at + anchor.size(),
            "\n    } else if ((" + names + ") && MAIN.$gameData.$availableVehicles[current][\"startDate\"] == mkdate(1,1,1920)) {"
            "\n      MAIN.$gameData.$availableVehicles[current][\"startDate\"] = $vehicles[current][\"startDate\"];");
    }
    return script;
}
} // namespace ocim
