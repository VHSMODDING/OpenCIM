// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs/Vfs.h"

#include <map>
#include <string>
#include <vector>

namespace ocim {

struct IntegrityResult {
    struct Count { std::size_t ok = 0, failed = 0; };
    std::map<std::string, Count> byExtension;
    std::vector<std::string> errors;
};

/// Decompresses every mounted file and parses the formats OpenCiM knows.
IntegrityResult checkIntegrity(const Vfs& vfs);

} // namespace ocim
