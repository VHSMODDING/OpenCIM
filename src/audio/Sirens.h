// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "audio/Mixer.h"
#include "game/ObjectCatalog.h"

#include <string_view>

namespace ocim {

/// Original, loopable synthesis of a regional emergency warning tone.
std::shared_ptr<const Mixer::Pcm> emergencySiren(std::string_view region, Visit duty);

} // namespace ocim
