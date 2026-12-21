// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/MacDisplay.h"
#include <SDL3/SDL.h>

#if defined(__APPLE__) && defined(__aarch64__)
#include <objc/message.h>
#include <objc/runtime.h>
#include <algorithm>

namespace ocim {
ui::DisplayCutout macDisplayCutout(SDL_Window* window) {
    if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN)) return {};
    SDL_Rect safe{};
    if (!SDL_GetWindowSafeArea(window, &safe) || safe.y <= 0) return {};
    // arm64 returns NSRect through objc_msgSend, including its four doubles.
    struct Rect { double x, y, width, height; };
    const auto send = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend);
    const auto sendRect = reinterpret_cast<Rect (*)(id, SEL)>(objc_msgSend);
    const auto responds = reinterpret_cast<BOOL (*)(id, SEL, SEL)>(objc_msgSend);
    const auto nswindow = static_cast<id>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr));
    if (!nswindow) return {};
    const id screen = send(nswindow, sel_registerName("screen"));
    const SEL leftSelector = sel_registerName("auxiliaryTopLeftArea"), rightSelector = sel_registerName("auxiliaryTopRightArea");
    if (!screen || !responds(screen, sel_registerName("respondsToSelector:"), leftSelector) ||
        !responds(screen, sel_registerName("respondsToSelector:"), rightSelector)) return {};
    const Rect left = sendRect(screen, leftSelector), right = sendRect(screen, rightSelector);
    const Rect frame = sendRect(screen, sel_registerName("frame"));
    int width = 0;
    SDL_GetWindowSize(window, &width, nullptr);
    if (frame.width <= 0 || left.width <= 0 || right.width <= 0) return {};
    const double scale = width / frame.width;
    return {std::clamp((left.x + left.width - frame.x) * scale, 0.0, static_cast<double>(width)),
            std::clamp((right.x - frame.x) * scale, 0.0, static_cast<double>(width)), static_cast<double>(safe.y)};
}
}
#else
namespace ocim {
ui::DisplayCutout macDisplayCutout(SDL_Window*) { return {}; }
}
#endif
