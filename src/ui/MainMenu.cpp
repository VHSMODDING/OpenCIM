// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainMenu.h"
#include "ui/Controls.h"
#include "formats/Dds.h"
#include "MenuArtwork.h"

#include <cstring>

#include <string_view>

namespace ocim::ui {
namespace {

constexpr std::string_view kSupportLink = R"gs(  // OpenCiM support link.
  $supportText = "Support me";
  if (MAIN.$language == "fr") $supportText = "Soutenez-moi";
  if (MAIN.$language == "de") $supportText = "Unterstütze mich";
  if (MAIN.$language == "es") $supportText = "Apóyame";
  if (MAIN.$language == "ja") $supportText = "Ko-fiで支援する";
  $menu.createButton($supportText, "support");
)gs";

} // namespace

std::string extendMainMenuScript(std::string script) {
    if (script.find("new_kofi_icon()") != std::string::npos) return script;
    const auto logo = script.find("with ($logo = new_control($menuArea)) {");
    const auto title = script.find("with ($title = new_control($menuArea)) {", logo);
    if (logo != std::string::npos && title != std::string::npos) {
        // Use the original artwork directly from the player's installation.
        script.insert(title, R"gs(with ($openLogo = new_control($menuArea)) {
  .setRect(int($menuArea.width*0.5)-64, $logo.top-6, 128, 48);
  .setImage(new_open_logo());
  .visible = true;
  .canActivate = false;
}

)gs");
        constexpr std::string_view logoRect = "int($buttonArea.top*0.5) - 84";
        if (const auto at = script.find(logoRect, logo); at != std::string::npos && at < title)
            script.replace(at, logoRect.size(), "int($buttonArea.top*0.5) - 62");
    }

    constexpr std::string_view action = "function buttonClick($text, $actionName) {";
    if (const auto at = script.find(action); at != std::string::npos)
        script.insert(at + action.size(), R"gs(
  if ($actionName == "support") {
    openURL("https://ko-fi.com/vhsmodding");
    return;
  }
)gs");

    constexpr std::string_view icon = "if ($icon && file_exists(";
    if (const auto at = script.find(icon); at != std::string::npos)
        script.insert(at, R"gs(if ($icon && $actionName == "support") {
    with ($image = new_control($button)) {
      .setRect(int(($button.width - max($button.getTextWidth(), 130)) * 0.5) - 39, 4, 30, 24);
      .setImage(new_kofi_icon());
      .visible = true;
      .canActivate = false;
      .clickThrough = true;
    }
  }
  )gs");
    // Keep both rows of the original external links within the viewport.
    constexpr std::string_view linkArea = ".setRect(10, $menuArea.height - 84, 266, 74);";
    if (const auto at = script.find(linkArea); at != std::string::npos)
        script.replace(at, linkArea.size(), ".setRect(10, $menuArea.height - 126, 266, 116);");
    return script;
}

std::string extendMainMenuActions(std::string script) {
    if (script.find("// OpenCiM support link.") != std::string::npos) return script;
    const auto main = script.find("event this.enter::[\"MainMenu\"]()");
    constexpr std::string_view quit = "$menu.createButton($strings.$menu_exit_button, \"exit\");";
    if (main != std::string::npos) {
        if (const auto at = script.find(quit, main); at != std::string::npos) {
            const auto line = script.rfind('\n', at);
            script.insert(line == std::string::npos ? at : line + 1, kSupportLink);
        }
    }
    return script;
}

namespace {

std::shared_ptr<TextureRef> menuImage(ByteView bytes, const std::string& path) {
    const DdsImage image = DdsImage::parse(bytes);
    const Bytes rgba = image.toRgba();
    auto texture = std::make_shared<TextureRef>();
    texture->path = path;
    texture->width = static_cast<int>(image.levels.front().width);
    texture->height = static_cast<int>(image.levels.front().height);
    texture->pixels.resize(rgba.size() / sizeof(std::uint32_t));
    std::memcpy(texture->pixels.data(), rgba.data(), rgba.size());
    return texture;
}

} // namespace

std::shared_ptr<TextureRef> supportIcon() { return menuImage(kKofiIcon, "pixels:kofi"); }
std::shared_ptr<TextureRef> openLogo() { return menuImage(kOpenLogo, "pixels:open-logo"); }

} // namespace ocim::ui
