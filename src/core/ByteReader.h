// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Error.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace ocim {

using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;

/// Bounds-checked little-endian reader. Every read past the end throws, so
/// damaged or hostile archives cannot make the parsers read out of range.
class ByteReader {
public:
    explicit ByteReader(ByteView data) : data_(data) {}

    std::size_t pos() const { return pos_; }
    std::size_t size() const { return data_.size(); }
    std::size_t remaining() const { return data_.size() - pos_; }
    bool atEnd() const { return pos_ == data_.size(); }

    void skip(std::size_t n) { require(n); pos_ += n; }

    ByteView view(std::size_t n) {
        require(n);
        auto v = data_.subspan(pos_, n);
        pos_ += n;
        return v;
    }

    std::uint8_t u8() { return view(1)[0]; }
    std::uint16_t u16() {
        auto v = view(2);
        return static_cast<std::uint16_t>(v[0] | (v[1] << 8));
    }
    std::int16_t i16() { return static_cast<std::int16_t>(u16()); }
    std::uint32_t u32() {
        auto v = view(4);
        return std::uint32_t(v[0]) | (std::uint32_t(v[1]) << 8) | (std::uint32_t(v[2]) << 16) |
               (std::uint32_t(v[3]) << 24);
    }
    float f32() {
        const std::uint32_t bits = u32();
        float f;
        std::memcpy(&f, &bits, sizeof f);
        return f;
    }

    /// Fixed-size, NUL-padded string field.
    std::string fixedString(std::size_t n) {
        auto v = view(n);
        std::size_t len = 0;
        while (len < n && v[len] != 0) ++len;
        return {reinterpret_cast<const char*>(v.data()), len};
    }

private:
    void require(std::size_t n) const {
        if (n > remaining())
            throw FormatError("unexpected end of data at offset " + std::to_string(pos_) + " (need " +
                              std::to_string(n) + " bytes, have " + std::to_string(remaining()) + ")");
    }

    ByteView data_;
    std::size_t pos_ = 0;
};

} // namespace ocim
