// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <memory>

namespace ocim::ui {

class TextureRef;

/// Replaces the logo and adds support for the Ko-fi action and icon.
std::string extendMainMenuScript(std::string script);
/// Inserts the localized Ko-fi button immediately before Quit.
std::string extendMainMenuActions(std::string script);
std::shared_ptr<TextureRef> supportIcon();
std::shared_ptr<TextureRef> openLogo();

} // namespace ocim::ui
