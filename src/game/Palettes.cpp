// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Palettes.h"

#include "core/Log.h"

namespace ocim {

Vec3 Palettes::pick(const std::string& path, std::uint32_t a, std::uint32_t b) {
    const auto [it, added] = images_.try_emplace(path);
    if (added) {
        try {
            it->second = BmpImage::parse(vfs_.read(path));
        } catch (const std::exception& e) {
            log::warning("palette " + path + ": " + e.what());
        }
    }
    const BmpImage& img = it->second;
    if (img.rgba.empty()) return {1, 1, 1};
    std::uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u;
    h = (h ^ h >> 15) * 0x2C1B3C6Du;
    h ^= h >> 13;
    const std::uint8_t* p = &img.rgba[std::size_t(h % (img.width * img.height)) * 4];
    return {static_cast<float>(p[0]) / 255, static_cast<float>(p[1]) / 255, static_cast<float>(p[2]) / 255};
}

} // namespace ocim
