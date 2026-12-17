// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <string>
#include <string_view>

namespace ocim {

/// ASCII lower-casing. The game's own paths are ASCII apart from a few
/// Latin-1 bytes, which are left untouched.
inline std::string toLower(std::string_view s) {
    std::string r(s);
    std::transform(r.begin(), r.end(), r.begin(),
                   [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; });
    return r;
}

/// "a/b/c.dds" -> "a/b" ("" when there is no slash).
inline std::string parentPath(std::string_view p) {
    const auto slash = p.rfind('/');
    return slash == std::string_view::npos ? std::string() : std::string(p.substr(0, slash));
}

/// "a/b/c.dds" -> ".dds", lower-cased ("" when there is none).
inline std::string extension(std::string_view p) {
    const auto dot = p.rfind('.');
    const auto slash = p.rfind('/');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return {};
    return toLower(p.substr(dot));
}

inline std::string stripExtension(std::string_view p) {
    return std::string(p.substr(0, p.size() - extension(p).size()));
}

} // namespace ocim
