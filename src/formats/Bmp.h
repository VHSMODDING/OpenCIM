// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

namespace ocim {

/// Uncompressed 8, 24 or 32-bit BMP: colour palettes and object footprints.
struct BmpImage {
    std::uint32_t width = 0, height = 0;
    Bytes rgba; ///< top row first

    static BmpImage parse(ByteView data);
};

} // namespace ocim
