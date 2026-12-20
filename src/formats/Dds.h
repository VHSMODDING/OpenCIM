// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

#include <cstdint>
#include <vector>

namespace ocim {

/// DDS image restricted to the pixel formats the game ships.
struct DdsImage {
    enum class Format { Dxt1, Dxt3, Dxt5, Bgra8, Bgr8 };
    struct Level {
        std::uint32_t width = 0, height = 0;
        Bytes data;
    };

    Format format = Format::Dxt1;
    bool cubeMap = false;
    std::vector<Level> levels; ///< mip chain of the image, or of the first cube face
    /// A cube map's other five faces (+X first is `levels`; then -X, +Y, -Y, +Z, -Z), each its mip chain.
    std::vector<std::vector<Level>> otherFaces;

    static DdsImage parse(ByteView data);
    /// Expands one mip level to RGBA8.
    Bytes toRgba(std::size_t level = 0) const;
};

} // namespace ocim
