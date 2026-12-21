// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <string_view>

namespace ocim {
inline constexpr std::string_view kSteamLocomotiveMesh = "metro/objects/vehicles/era1/steam-locomotive/steam-locomotive.object";
// Inner glass only, excluding the black metal frames in the 512 x 256 atlas.
inline constexpr std::array<std::array<float, 4>, 3> kSteamCabinWindows{{
    {218.5f / 512, 102.0f / 256, 225.0f / 512, 119.5f / 256},
    {234.5f / 512, 102.0f / 256, 241.0f / 512, 119.5f / 256},
    {247.5f / 512, 102.0f / 256, 253.0f / 512, 119.5f / 256},
}};
} // namespace ocim
