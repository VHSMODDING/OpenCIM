// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/Dds.h"

#include <algorithm>
#include <array>

namespace ocim {
namespace {

constexpr std::uint32_t fourCC(char a, char b, char c, char d) {
    return std::uint32_t(std::uint8_t(a)) | std::uint32_t(std::uint8_t(b)) << 8 | std::uint32_t(std::uint8_t(c)) << 16 |
           std::uint32_t(std::uint8_t(d)) << 24;
}

using Pixel = std::array<std::uint8_t, 4>;

Pixel from565(std::uint16_t c) {
    const unsigned r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    return {static_cast<std::uint8_t>(r << 3 | r >> 2), static_cast<std::uint8_t>(g << 2 | g >> 4),
            static_cast<std::uint8_t>(b << 3 | b >> 2), 255};
}

void decodeColor(ByteReader& r, bool allowTransparent, std::array<Pixel, 16>& out) {
    const std::uint16_t c0 = r.u16(), c1 = r.u16();
    std::uint32_t bits = r.u32();
    std::array<Pixel, 4> p{from565(c0), from565(c1), Pixel{}, Pixel{}};
    const bool four = c0 > c1 || !allowTransparent;
    for (int i = 0; i < 3; ++i) {
        p[2][i] = static_cast<std::uint8_t>(four ? (2 * p[0][i] + p[1][i]) / 3 : (p[0][i] + p[1][i]) / 2);
        p[3][i] = static_cast<std::uint8_t>(four ? (p[0][i] + 2 * p[1][i]) / 3 : 0);
    }
    p[2][3] = 255;
    p[3][3] = four ? 255 : 0;
    for (auto& px : out) {
        px = p[bits & 3];
        bits >>= 2;
    }
}

void decodeAlpha(ByteReader& r, std::array<std::uint8_t, 16>& out) {
    const unsigned a0 = r.u8(), a1 = r.u8();
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= std::uint64_t(r.u8()) << (8 * i);
    std::array<std::uint8_t, 8> a{static_cast<std::uint8_t>(a0), static_cast<std::uint8_t>(a1)};
    if (a0 > a1) {
        for (unsigned i = 1; i < 7; ++i) a[i + 1] = static_cast<std::uint8_t>(((7 - i) * a0 + i * a1) / 7);
    } else {
        for (unsigned i = 1; i < 5; ++i) a[i + 1] = static_cast<std::uint8_t>(((5 - i) * a0 + i * a1) / 5);
        a[6] = 0;
        a[7] = 255;
    }
    for (auto& v : out) {
        v = a[bits & 7];
        bits >>= 3;
    }
}

} // namespace

DdsImage DdsImage::parse(ByteView data) {
    ByteReader r(data);
    if (r.u32() != fourCC('D', 'D', 'S', ' ') || r.u32() != 124) throw FormatError("DDS: bad header");
    r.skip(4); // flags
    const std::uint32_t height = r.u32(), width = r.u32();
    r.skip(8); // pitch, depth
    const std::uint32_t mipCount = std::max(1u, r.u32());
    r.skip(44 + 8); // reserved, pixel format size and flags
    const std::uint32_t code = r.u32(), bitCount = r.u32();
    const std::uint32_t redMask = r.u32();
    r.skip(12 + 4); // remaining masks, caps
    const std::uint32_t caps2 = r.u32();
    r.skip(12);

    DdsImage img;
    img.cubeMap = caps2 & 0x200;
    if (code == fourCC('D', 'X', 'T', '1')) img.format = Format::Dxt1;
    else if (code == fourCC('D', 'X', 'T', '3')) img.format = Format::Dxt3;
    else if (code == fourCC('D', 'X', 'T', '5')) img.format = Format::Dxt5;
    else if (code == 0 && bitCount == 32 && redMask == 0x00FF0000) img.format = Format::Bgra8;
    else if (code == 0 && bitCount == 24 && redMask == 0x00FF0000) img.format = Format::Bgr8;
    else throw FormatError("DDS: unsupported pixel format");
    if (!width || !height || width > 16384 || height > 16384 || mipCount > 15) throw FormatError("DDS: invalid size");

    const int faces = img.cubeMap ? 6 : 1;
    for (int face = 0; face < faces; ++face) {
    std::vector<Level>& chain = face == 0 ? img.levels : img.otherFaces.emplace_back();
    for (std::uint32_t i = 0; i < mipCount; ++i) {
        Level level;
        level.width = std::max(1u, width >> i);
        level.height = std::max(1u, height >> i);
        std::size_t size = 0;
        switch (img.format) {
        case Format::Dxt1: size = std::size_t((level.width + 3) / 4) * ((level.height + 3) / 4) * 8; break;
        case Format::Dxt3:
        case Format::Dxt5: size = std::size_t((level.width + 3) / 4) * ((level.height + 3) / 4) * 16; break;
        case Format::Bgra8: size = std::size_t(level.width) * level.height * 4; break;
        case Format::Bgr8: size = std::size_t(level.width) * level.height * 3; break;
        }
        if (i > 0 && r.remaining() < size) {
            if (face == 0) break; // tolerate an incomplete mip chain
            throw FormatError("DDS: incomplete cube map");
        }
        const ByteView v = r.view(size);
        level.data.assign(v.begin(), v.end());
        chain.push_back(std::move(level));
    }
    }
    return img;
}

Bytes DdsImage::toRgba(std::size_t index) const {
    const Level& level = levels.at(index);
    const std::size_t w = level.width, h = level.height;
    Bytes out(w * h * 4);
    ByteReader r(level.data);
    if (format == Format::Bgra8 || format == Format::Bgr8) {
        for (std::size_t i = 0; i < w * h; ++i) {
            out[i * 4 + 2] = r.u8();
            out[i * 4 + 1] = r.u8();
            out[i * 4] = r.u8();
            out[i * 4 + 3] = format == Format::Bgra8 ? r.u8() : 255;
        }
        return out;
    }
    for (std::size_t by = 0; by < h; by += 4)
        for (std::size_t bx = 0; bx < w; bx += 4) {
            std::array<Pixel, 16> px;
            std::array<std::uint8_t, 16> alpha;
            if (format == Format::Dxt5) decodeAlpha(r, alpha);
            if (format == Format::Dxt3) {
                for (std::size_t i = 0; i < 16; i += 2) {
                    const auto bits = r.u8();
                    alpha[i] = static_cast<std::uint8_t>((bits & 15) * 17);
                    alpha[i + 1] = static_cast<std::uint8_t>((bits >> 4) * 17);
                }
            }
            decodeColor(r, format == Format::Dxt1, px);
            for (std::size_t i = 0; i < 16; ++i) {
                const std::size_t x = bx + i % 4, y = by + i / 4;
                if (x >= w || y >= h) continue;
                if (format == Format::Dxt5 || format == Format::Dxt3) px[i][3] = alpha[i];
                std::copy(px[i].begin(), px[i].end(), out.begin() + static_cast<std::ptrdiff_t>((y * w + x) * 4));
            }
        }
    return out;
}

} // namespace ocim
