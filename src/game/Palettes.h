// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "formats/Bmp.h"
#include "vfs/Vfs.h"

#include <cstdint>
#include <map>
#include <string>

namespace ocim {

/// Colours picked from the objects' palettes. Which pixel the original engine
/// chooses is unknown; a hash of the key gives a varied and stable result.
class Palettes {
public:
    explicit Palettes(const Vfs& vfs) : vfs_(vfs) {}
    /// White when the palette cannot be read.
    Vec3 pick(const std::string& path, std::uint32_t a, std::uint32_t b);

private:
    const Vfs& vfs_;
    std::map<std::string, BmpImage> images_;
};

} // namespace ocim
