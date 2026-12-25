// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"
#include <algorithm>
#include <cstdint>
#include <utility>

namespace ocim {
// Smooth stair steps at station arches only where both axes cross an
// edge. A straight bar, even one texel wide, keeps its original coverage.
inline void smoothStationWindows(Bytes& mask, std::uint32_t w, std::uint32_t h) {
    const Bytes source = mask;
    const std::size_t stride = 4 * static_cast<std::size_t>(w);
    for (std::size_t y = 1; y + 1 < h; ++y) {
        for (std::size_t x = 1; x + 1 < w; ++x) {
            const auto* p = source.data() + y * stride + x * 4;
            if (p[-4] == p[4] || *(p - stride) == p[stride]) continue;
            // Keep tint and inferred coverage premultiplied by the same weights.
            for (int c = 0; c < 3; ++c)
                mask[y * stride + x * 4 + c] = (4 * p[c] + p[c - 4] + p[c + 4] +
                                                (p - stride)[c] + p[stride + c] + 4) / 8;
        }
    }
}

struct WindowCandidates {
    Bytes coverage;
    Bytes crisp;
    bool grains;
    bool attenuatesDiffuse(std::size_t pixel) const { return grains && !crisp[pixel]; }
};

// Keep authored specular panes even when the rest of the atlas is grainy.
inline WindowCandidates buildingWindowCandidates(const Bytes& rgba, std::uint32_t w, std::uint32_t h, int threshold = 155) {
    const std::size_t count = static_cast<std::size_t>(w) * h;
    Bytes candidates(count);
    bool grains = false;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* p = &rgba[i * 4];
        const auto lo = std::min({p[0], p[1], p[2]}), hi = std::max({p[0], p[1], p[2]});
        candidates[i] = lo >= threshold && hi - lo <= 45;
    }
    const Bytes crisp = candidates;
    // Some specular maps paint the glass as grey grain (Amsterdam's canal
    // houses, some corner houses): only scattered grains pass the
    // threshold, and windows lit in specks. There, take every greyish
    // texel down to a low threshold and close the holes between grains
    // (one texel grown, then shrunk). Crisp maps keep their own mask, with
    // the mullions: the grainy mask is used only when the crisp one covers
    // less than 35 % of it.
    {
        Bytes soft(count), grown(count, 0);
        for (std::size_t i = 0; i < count; ++i) {
            const auto* p = &rgba[i * 4];
            const auto lo = std::min({p[0], p[1], p[2]}), hi = std::max({p[0], p[1], p[2]});
            soft[i] = lo >= 70 && hi - lo <= 60;
        }
        const auto around = [&](const Bytes& in, std::size_t i, bool all) {
            const std::size_t x = i % w, y = i / w;
            for (std::size_t yy = y ? y - 1 : 0; yy <= std::min<std::size_t>(y + 1, h - 1); ++yy)
                for (std::size_t xx = x ? x - 1 : 0; xx <= std::min<std::size_t>(x + 1, w - 1); ++xx)
                    if (static_cast<bool>(in[yy * w + xx]) != all) return !all;
            return all;
        };
        for (std::size_t i = 0; i < count; ++i) grown[i] = around(soft, i, false);
        std::size_t crispCount = 0, grainy = 0;
        for (std::size_t i = 0; i < count; ++i) {
            soft[i] = around(grown, i, true);
            crispCount += candidates[i] != 0;
            grainy += soft[i] != 0;
        }
        if (grainy > 0 && crispCount * 100 < grainy * 35) {
            candidates = std::move(soft);
            grains = true;
        }
    }
    return {std::move(candidates), crisp, grains};
}
} // namespace ocim
