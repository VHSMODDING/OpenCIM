// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs/Vfs.h"

#include <string>
#include <vector>

namespace ocim {

struct MapInfo {
    std::string path;      ///< the .grid file
    std::string title;     ///< UTF-8 name from the game's own texts, or derived from the path
    bool scenario = false; ///< campaign mission rather than a free-play city
};

/// Every installed map with its English name: cities first, then scenarios.
std::vector<MapInfo> listMaps(const Vfs& vfs);

} // namespace ocim
