// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

#include <cstdint>
#include <vector>

namespace ocim {

/// DDS image restricted to the pixel formats the game ships.
struct DdsImage {
    enum class Format { Dxt1, Dxt5, Bgra8, Bgr8 };
    struct Level {
        std::uint32_t width = 0, height = 0;
        Bytes data;
    };

    Format format = Format::Dxt1;
    bool cubeMap = false;
    std::vector<Level> levels; ///< mip chain of the image, or of the first cube face

    static DdsImage parse(ByteView data);
    /// Expands one mip level to RGBA8.
    Bytes toRgba(std::size_t level = 0) const;
};

} // namespace ocim
