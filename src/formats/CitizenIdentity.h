// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace ocim {
struct CitizenIdentity {
    // Placement indices in Citizens; remapped to saved map items by Simulation.
    std::uint32_t home = 0xffffffffu, work = 0xffffffffu;
    std::uint8_t kind = 0, duty = 0;
    std::uint32_t identifier = 0xffffffffu; ///< original script-facing ID, if known
    std::uint32_t characterChoice = 0xffffffffu; ///< index in the original character list
    static std::uint32_t generatedId(std::uint32_t index) { return (index * 1103515245u + 12345u) & 0x7fffffffu; }
};
}
