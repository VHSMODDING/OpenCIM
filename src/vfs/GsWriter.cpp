// SPDX-License-Identifier: GPL-3.0-or-later
#include "vfs/GsWriter.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <zlib.h>

namespace ocim {
namespace {

void put32(Bytes& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void set32(Bytes& out, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
}

constexpr std::size_t kNameSize = 128;
// The archives end with a chunk of 44 bytes of text that no reader looks at.
constexpr std::size_t kClosingSize = 44;
constexpr char kClosing[] = "Written by OpenCiM";

} // namespace

Bytes writeGsArchive(const std::vector<std::pair<std::string, Bytes>>& files) {
    std::vector<Bytes> packed;
    for (const auto& [name, data] : files) {
        if (name.empty() || name.size() >= kNameSize) throw std::runtime_error("archive: bad file name '" + name + "'");
        uLongf size = compressBound(static_cast<uLong>(data.size()));
        Bytes z(size);
        std::uint8_t dummy = 0;
        if (compress2(z.data(), &size, data.empty() ? &dummy : data.data(), static_cast<uLong>(data.size()), Z_BEST_COMPRESSION) != Z_OK)
            throw std::runtime_error("archive: cannot compress " + name);
        z.resize(size);
        packed.push_back(std::move(z));
    }
    const std::uint32_t directory = 4 + static_cast<std::uint32_t>(files.size()) * (8 + 16 + kNameSize);
    Bytes out;
    put32(out, 0x30315347); // "GS10"
    put32(out, 0);          // size, below
    put32(out, 0x01000000);
    put32(out, 0); // root size, below
    put32(out, 0x01100000);
    put32(out, directory);
    put32(out, static_cast<std::uint32_t>(files.size()));
    // Data offsets count from the root chunk's body, at 16.
    std::uint32_t offset = 8 + directory + 8;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& [name, data] = files[i];
        put32(out, 0x01120000);
        put32(out, 16 + kNameSize);
        for (std::size_t k = 0; k < 4; ++k) out.push_back(k < data.size() ? data[k] : 0);
        put32(out, offset);
        put32(out, static_cast<std::uint32_t>(data.size()));
        put32(out, static_cast<std::uint32_t>(packed[i].size()));
        const std::size_t at = out.size();
        out.resize(at + kNameSize, 0);
        std::memcpy(out.data() + at, name.data(), name.size());
        offset += static_cast<std::uint32_t>((packed[i].size() + 3) & ~std::size_t(3));
    }
    put32(out, 0x01200000);
    const std::size_t dataSize = out.size();
    put32(out, 0);
    for (const Bytes& z : packed) {
        out.insert(out.end(), z.begin(), z.end());
        out.resize((out.size() + 3) & ~std::size_t(3), 0);
    }
    set32(out, dataSize, static_cast<std::uint32_t>(out.size() - dataSize - 4));
    set32(out, 12, static_cast<std::uint32_t>(out.size() - 16));
    put32(out, 1);
    put32(out, kClosingSize);
    const std::size_t closing = out.size();
    out.resize(closing + kClosingSize, 0);
    std::memcpy(out.data() + closing, kClosing, sizeof(kClosing) - 1);
    set32(out, 4, static_cast<std::uint32_t>(out.size() - 8));
    return out;
}

} // namespace ocim
