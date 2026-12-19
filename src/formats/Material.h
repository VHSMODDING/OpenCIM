// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

#include <cstdint>
#include <string>

namespace ocim {

/// Contents of a .material file. Layout: docs/formats/material.md.
struct Material {
    /// Use of the diffuse map's alpha channel. With a colour map, continuous
    /// alpha is a tint mask; binary DXT1 transparency still cuts holes.
    enum class Alpha {
        None,
        Test,  ///< cut out
        Blend, ///< translucent
    };

    std::string name;
    std::uint32_t flags = 0;     ///< 24 bits; see docs for the meaning of each
    float opacity = 1;
    std::uint32_t color = 0xFF808080; ///< diffuse colour, RGBA bytes
    Alpha alpha = Alpha::None;
    std::string diffuse;
    std::string normal;
    std::string specular;
    std::string illumination;
    std::string occlusion;       ///< sampled with the second UV set

    /// The main UV set is stored second and the occlusion one first.
    bool swapUv() const { return flags & 0x400; }
    /// Drawn on top of another surface at the same height.
    bool decal() const { return flags & 0x200; }

    /// Binary texture alpha is transparency even when a palette also tints
    /// the object (bicycle spokes, railings). Continuous alpha can be paint.
    bool cutsOut(bool tintMask = false, bool binaryAlpha = false) const {
        return alpha == Alpha::Test && (!tintMask || binaryAlpha);
    }

    static Material parse(ByteView data);
};

} // namespace ocim
