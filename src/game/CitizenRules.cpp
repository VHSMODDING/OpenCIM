// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/CitizenRules.h"

#include "core/Log.h"

#include <algorithm>
#include <cstdlib>

namespace ocim {
namespace {

// "20 * $shoppingMultiplier": the multipliers follow the economy and are 1 in
// its neutral state, so the leading number is the value.
float leadingNumber(const std::string& text) { return static_cast<float>(std::strtod(text.c_str(), nullptr)); }

std::string text(const ScriptCall& call, std::size_t i) {
    const auto* s = i < call.args.size() ? std::get_if<std::string>(&call.args[i]) : nullptr;
    return s ? *s : std::string();
}

} // namespace

void CitizenRules::read(std::string_view script) {
    const std::string source = stripComments(script);
    const auto assign = [&](const char* name, float& value) {
        const std::string v = scanAssignment(source, name);
        if (!v.empty()) value = leadingNumber(v);
    };
    assign("$grid.citizens.minCycleDuration", minCycle);
    assign("$grid.citizens.maxCycleDuration", maxCycle);
    assign("$grid.citizens.homeMultiplier", homeMultiplier);

    for (const ScriptCall& call : scanCalls(source)) {
        if (call.function == "addCar" && call.raw.size() >= 4) {
            Car car;
            car.visit = call.raw[0];
            car.citizen = citizenKind(call.raw[1]);
            car.eras = static_cast<unsigned>(std::strtoul(call.raw[2].c_str(), nullptr, 0));
            car.weight = leadingNumber(call.raw[3]);
            for (std::size_t i = 4; i < call.raw.size(); ++i)
                if (std::string m = text(call, i); !m.empty()) car.models.push_back(std::move(m));
            if (car.citizen >= 0) cars.push_back(std::move(car));
        } else if (call.function == "addCharacter" && call.raw.size() >= 4) {
            Character c{citizenKind(call.raw[0]), static_cast<unsigned>(std::strtoul(call.raw[1].c_str(), nullptr, 0)), text(call, 3)};
            if (c.citizen >= 0 && !c.model.empty()) characters.push_back(std::move(c));
        } else if (call.function == "setUtilProbability" && call.raw.size() >= 2) {
            if (const Visit v = visitKind(call.raw[0]); v != Visit::None) dutyProbability[static_cast<std::size_t>(v)] = std::clamp(leadingNumber(call.raw[1]), 0.0f, 1.0f);
        } else if (call.function == "setPriceSignificance" && call.raw.size() >= 2) {
            if (const int kind = citizenKind(call.raw[0]); kind >= 0) priceSignificance[static_cast<std::size_t>(kind)] = leadingNumber(call.raw[1]);
        } else if (call.function == "setReasonProbability" && call.raw.size() >= 5) {
            if (const int kind = citizenKind(call.raw[0]); kind >= 0)
                reasons[static_cast<std::size_t>(kind)] = {leadingNumber(call.raw[1]), leadingNumber(call.raw[2]), leadingNumber(call.raw[3]), leadingNumber(call.raw[4])};
        }
    }
}

CitizenRules CitizenRules::load(const Vfs& vfs) {
    CitizenRules rules;
    std::vector<std::string> scripts{"metro/scripts/environment.script", "metro/scripts/economy.script", "metro/scripts/game.script"};
    for (const auto& [key, file] : vfs.files())
        if (key.starts_with("addons/") && key.ends_with("/scripts/game.script")) scripts.push_back(file.path);
    for (const std::string& s : scripts) {
        if (vfs.exists(s)) rules.read(vfs.readText(s));
        else log::warning("citizen rules: " + s + " is missing");
    }
    return rules;
}

float CitizenRules::carMultiplier(std::size_t citizens, float privateCars) {
    const float n = static_cast<float>(citizens);
    const float share = citizens < 18000 ? 500 / std::max(1.0f, n - 22550) + 0.89f : 9000 / std::max(1.0f, n - 1300) + 0.24f;
    return std::clamp(share, 0.0f, 1.0f) * privateCars * 0.01f;
}

} // namespace ocim
