// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "audio/Mixer.h"
#include "game/ObjectCatalog.h"

#include <string>
#include <string_view>

namespace ocim {

/// Generated loop, or an empty path for an unknown duty or region.
std::string sirenLoopPath(std::string_view region, Visit duty);

/// Synthesized fallback for missing or damaged loops.
std::shared_ptr<const Mixer::Pcm> emergencySiren(std::string_view region, Visit duty);

} // namespace ocim
