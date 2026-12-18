// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace ocim {

/// The graphics settings, kept where the original keeps them: lines such as
/// `$shadows = 2;` in userdata/settings.script. OpenCiM also stores the city resolution, adaptive scaling and drawing
/// distance in that file.
struct GraphicsSettings {
    int shadows = 2;         ///< 0 off, 1 low, 2 high
    int antialiasing = 4;    ///< samples a pixel: 0, 2, 4 or 6
    int anisotropy = 8;      ///< 0, or 2 to 32
    bool vsync = true;
    bool lightModels = true; ///< the game's lighter meshes further than 300 m, as the original does
    bool adaptiveResolution = true; ///< lower the city resolution during sustained slow frames
    int renderScale = 100;   ///< resolution of the city in percent of the window's, 50 to 100
    /// How far vehicles and people stay drawn, in percent of the original's
    /// distance (100: hidden once smaller than a few pixels), 100 to 400.
    int agentDistance = 100;

    /// Reads the variables it finds in `script`, and limits them to valid values.
    void read(std::string_view script);
    /// `script` with these settings written in: lines that exist are replaced,
    /// the others are added at the end. The rest is kept.
    std::string writeTo(std::string script) const;

    bool operator==(const GraphicsSettings&) const = default;
};

} // namespace ocim
