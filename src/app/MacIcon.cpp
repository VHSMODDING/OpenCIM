// SPDX-License-Identifier: GPL-3.0-or-later
// The Dock icon of OpenCiM on macOS: the game's own icon, as Steam's shortcut
// keeps it on the player's computer. Plain C++ through the Objective-C runtime.
#include "app/MacIcon.h"

#if defined(__APPLE__) && defined(OPENCIM_MAC_ICON)
#include <objc/message.h>
#include <objc/runtime.h>

#include <cstdlib>
#include <filesystem>
#include <string>

namespace ocim {

void useMacIcon() {
    std::error_code error;
    // The path given to the build, or Steam's shortcut in this player's home
    // (a downloaded release was built on another computer).
    std::string icon = OPENCIM_MAC_ICON;
    if (!std::filesystem::is_regular_file(icon, error)) {
        const char* home = std::getenv("HOME");
        if (!home) return;
        icon = std::string(home) + "/Applications/Cities in Motion.app/Contents/Resources/shortcut.icns";
        if (!std::filesystem::is_regular_file(icon, error)) return;
    }
    using Send = id (*)(id, SEL);
    using SendObject = id (*)(id, SEL, id);
    using SendText = id (*)(id, SEL, const char*);
    const auto send = reinterpret_cast<Send>(objc_msgSend);
    const auto sendObject = reinterpret_cast<SendObject>(objc_msgSend);
    const auto sendText = reinterpret_cast<SendText>(objc_msgSend);
    const id path = sendText(reinterpret_cast<id>(objc_getClass("NSString")), sel_registerName("stringWithUTF8String:"), icon.c_str());
    const id image = sendObject(send(reinterpret_cast<id>(objc_getClass("NSImage")), sel_registerName("alloc")), sel_registerName("initWithContentsOfFile:"), path);
    if (!image) return;
    const id app = send(reinterpret_cast<id>(objc_getClass("NSApplication")), sel_registerName("sharedApplication"));
    sendObject(app, sel_registerName("setApplicationIconImage:"), image);
    send(image, sel_registerName("release"));
}

} // namespace ocim
#else
namespace ocim {
void useMacIcon() {}
} // namespace ocim
#endif
