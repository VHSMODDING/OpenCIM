// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/ObjectCatalog.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ocim {

/// How citizens behave, read from the game's own scripts (game.script,
/// economy.script, environment.script). See docs/formats/scripts.md.
struct CitizenRules {
    /// grid.citizens.addCar(visit, citizen, eras, weight, model, trailer...)
    /// Without a model the weight stands for citizens who own no car.
    struct Car {
        std::string visit; ///< GRID_VISIT_* constant
        int citizen = 0;
        unsigned eras = 0; ///< bit 0: era 1 ... bit 3: era 4
        float weight = 0;
        std::vector<std::string> models;
    };
    /// grid.citizens.addCharacter(citizen, eras, gender, model)
    struct Character {
        int citizen = 0;
        unsigned eras = 0;
        std::string model;
    };
    struct Reasons { float work = 0, shopping = 0, leisure = 0, government = 0; };

    std::vector<Car> cars;
    std::vector<Character> characters;
    std::array<Reasons, kCitizenKinds> reasons{};
    /// Chance that a job with a duty sends the citizen out: setUtilProbability.
    std::array<float, kVisitKinds> dutyProbability{};
    float minCycle = 300, maxCycle = 600; ///< seconds from one departure to the next
    float homeMultiplier = 1;
    /// setPriceSignificance, before economy.script's multiplier: seconds a
    /// unit of ticket price is worth to each kind of citizen.
    std::array<float, kCitizenKinds> priceSignificance{0.11f, 0.09f, 0.03f, 0.15f, 0.07f, 0.13f, 0.20f};

    static CitizenRules load(const Vfs& vfs);
    /// Adds the calls found in one script.
    void read(std::string_view script);

    /// Share of the car owners that drive, for a population. `privateCars` is
    /// the game's setting in percent: 60 easy, 80 medium, 100 hard.
    static float carMultiplier(std::size_t citizens, float privateCars = 80);
};

} // namespace ocim
