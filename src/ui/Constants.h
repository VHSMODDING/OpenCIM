// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Interpreter.h"

namespace ocim::ui {

/// Defines the engine's named numbers (GRIDMODE_*, GRID_ITEM_*, MATERIAL_*,
/// ALIGN_*, BORDER_*, BLEND_*...) with the original engine's values.
void installConstants(script::Interpreter& in);

} // namespace ocim::ui
