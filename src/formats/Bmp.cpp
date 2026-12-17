// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/Bmp.h"

namespace ocim {

BmpImage BmpImage::parse(ByteView data) {
    ByteReader r(data);
    if (r.u16() != 0x4D42) throw FormatError("BMP: bad magic");
    r.skip(8);
    const std::uint32_t pixelOffset = r.u32();
    const std::uint32_t headerSize = r.u32();
    if (headerSize < 40) throw FormatError("BMP: unsupported header");
    const auto width = static_cast<std::int32_t>(r.u32());
    const auto rawHeight = static_cast<std::int32_t>(r.u32());
    r.skip(2);
    const unsigned bits = r.u16();
    if (r.u32() != 0 || (bits != 8 && bits != 24 && bits != 32)) throw FormatError("BMP: unsupported pixel format");
    if (width <= 0 || width > 16384 || rawHeight == 0 || rawHeight > 16384 || rawHeight < -16384) throw FormatError("BMP: invalid size");

    ByteView colors;
    std::size_t colorCount = 0;
    if (bits == 8) {
        r.skip(12);
        colorCount = r.u32();
        if (colorCount == 0) colorCount = 256;
        if (colorCount > 256) throw FormatError("BMP: invalid colour table");
        ByteReader table(data);
        table.skip(14 + std::size_t(headerSize));
        colors = table.view(colorCount * 4);
    }

    BmpImage img;
    const bool bottomUp = rawHeight > 0;
    img.width = static_cast<std::uint32_t>(width);
    img.height = static_cast<std::uint32_t>(bottomUp ? rawHeight : -rawHeight);
    const std::size_t pixelSize = bits / 8;
    const std::size_t stride = (img.width * pixelSize + 3) / 4 * 4;
    ByteReader file(data);
    file.skip(pixelOffset);
    const ByteView pixels = file.view(stride * img.height);
    img.rgba.resize(std::size_t(img.width) * img.height * 4);
    for (std::size_t y = 0; y < img.height; ++y) {
        const std::uint8_t* row = pixels.data() + stride * (bottomUp ? img.height - 1 - y : y);
        for (std::size_t x = 0; x < img.width; ++x) {
            std::uint8_t* out = &img.rgba[(y * img.width + x) * 4];
            const std::uint8_t* in = row + x * pixelSize;
            if (bits == 8) {
                if (*in >= colorCount) throw FormatError("BMP: colour index out of range");
                in = colors.data() + std::size_t(*in) * 4;
            }
            out[0] = in[2];
            out[1] = in[1];
            out[2] = in[0];
            out[3] = 255;
        }
    }
    return img;
}

} // namespace ocim
