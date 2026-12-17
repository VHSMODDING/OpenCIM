// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"

#include <string>
#include <utility>
#include <vector>

namespace ocim {

/// A "GS10" archive holding these files, laid out as the game's own
/// writePackage does (docs/formats/gs-archive.md): no location chunk, so that
/// the files appear in a folder named after the archive.
Bytes writeGsArchive(const std::vector<std::pair<std::string, Bytes>>& files);

} // namespace ocim
