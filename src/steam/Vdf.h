// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ocim {

/// Node of Valve's text KeyValues format (libraryfolders.vdf, appmanifest_*.acf).
/// Keys are compared without regard to case, as Steam does.
struct VdfNode {
    std::string value;
    std::vector<std::pair<std::string, VdfNode>> children;

    const VdfNode* find(std::string_view key) const;
    /// Value of a direct child, or "" when missing.
    std::string text(std::string_view key) const;

    /// Throws FormatError on malformed input.
    static VdfNode parse(std::string_view source);
};

} // namespace ocim
