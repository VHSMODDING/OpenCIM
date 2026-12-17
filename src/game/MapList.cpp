// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/MapList.h"

#include "core/Log.h"
#include "core/Text.h"
#include "game/ObjectCatalog.h"
#include "game/Texts.h"

#include <algorithm>

namespace ocim {

std::vector<MapInfo> listMaps(const Vfs& vfs) {
    const Texts texts = Texts::load(vfs);
    std::vector<MapInfo> maps;
    for (const auto& [key, file] : vfs.files()) {
        if (!key.ends_with(".grid")) continue;
        MapInfo map;
        map.path = file.path;
        // Cities are maps/<name>.grid, scenarios maps/<name>/map.grid.
        const std::string base = stripExtension(file.path);
        const std::string folder = parentPath(base);
        map.scenario = toLower(base).ends_with("/map");
        const std::string id = map.scenario ? folder.substr(folder.rfind('/') + 1) : base.substr(folder.empty() ? 0 : folder.size() + 1);

        if (map.scenario) {
            // The base game shortens "scenario01" to "s01" in its texts.
            const std::string textId = id.starts_with("scenario") ? "s" + id.substr(8) : id;
            map.title = texts.find("$" + textId + "_location_text");
        }
        if (map.title.empty() && vfs.exists(base + ".scenario")) {
            try {
                // $cityName = MAIN.$strings.$cityname_berlin;
                const std::string value = scanAssignment(stripComments(vfs.readText(base + ".scenario")), "$cityName");
                const auto name = value.rfind('$');
                map.title = name == std::string::npos ? Texts::unquote(value) : texts.find(value.substr(name));
            } catch (const std::exception& e) {
                log::warning("scenario " + base + ": " + e.what());
            }
        }
        if (map.title.empty()) map.title = id;
        maps.push_back(std::move(map));
    }
    std::stable_sort(maps.begin(), maps.end(), [](const MapInfo& a, const MapInfo& b) {
        return a.scenario != b.scenario ? b.scenario : !a.scenario && a.title < b.title;
    });
    return maps;
}

} // namespace ocim
