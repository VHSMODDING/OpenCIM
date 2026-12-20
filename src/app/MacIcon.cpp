// SPDX-License-Identifier: GPL-3.0-or-later
// The Dock icon of OpenCiM on macOS: the game's own icon (src/app/assets),
// built into the executable so it shows even outside OpenCiM.app. Plain C++
// through the Objective-C runtime.
#include "app/MacIcon.h"

#if defined(__APPLE__) && defined(OPENCIM_MAC_ICON)
#include <objc/message.h>
#include <objc/runtime.h>

#include "MacIconData.h"

namespace ocim {

void useMacIcon() {
    using Send = id (*)(id, SEL);
    using SendObject = id (*)(id, SEL, id);
    using SendBytes = id (*)(id, SEL, const void*, unsigned long);
    const auto send = reinterpret_cast<Send>(objc_msgSend);
    const auto sendObject = reinterpret_cast<SendObject>(objc_msgSend);
    const auto sendBytes = reinterpret_cast<SendBytes>(objc_msgSend);
    const id data = sendBytes(reinterpret_cast<id>(objc_getClass("NSData")), sel_registerName("dataWithBytes:length:"), kMacIcon, sizeof(kMacIcon));
    if (!data) return;
    const id image = sendObject(send(reinterpret_cast<id>(objc_getClass("NSImage")), sel_registerName("alloc")), sel_registerName("initWithData:"), data);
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
