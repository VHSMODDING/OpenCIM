// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs/Vfs.h"

#include <string>

namespace ocim {

/// The English texts of the game and its add-ons.
class Texts {
public:
    static Texts load(const Vfs& vfs);
    /// Text with a name such as "$vehicle_bus01" in UTF-8, or "".
    std::string find(const std::string& name) const;
    /// Value of a plain "..." literal in UTF-8, or "".
    static std::string unquote(const std::string& literal);

private:
    std::string source_;
};

} // namespace ocim
