// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ui/DisplayCutout.h"

struct SDL_Window;
namespace ocim {
/// Actual camera housing on the window's current display, in window points.
ui::DisplayCutout macDisplayCutout(SDL_Window* window);
}
