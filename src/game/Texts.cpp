// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/Texts.h"

#include "core/Log.h"
#include "game/ObjectCatalog.h"

namespace ocim {
namespace {

/// The game's texts use a single-byte Western encoding. The C1 range
/// (typographic quotes in Windows-1252) does not occur in names.
std::string latin1ToUtf8(std::string_view s) {
    std::string out;
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x80) {
            out += c;
        } else {
            out += static_cast<char>(0xC0 | u >> 6);
            out += static_cast<char>(0x80 | (u & 0x3F));
        }
    }
    return out;
}

} // namespace

Texts Texts::load(const Vfs& vfs) {
    Texts texts;
    for (const auto& [key, file] : vfs.files()) {
        if (!key.ends_with("/strings/en_us.strings")) continue;
        try {
            texts.source_ += stripComments(vfs.readText(key)) + "\n";
        } catch (const std::exception& e) {
            log::warning("texts " + file.path + ": " + e.what());
        }
    }
    return texts;
}

std::string Texts::unquote(const std::string& s) {
    return s.size() >= 2 && s.front() == '"' && s.back() == '"' ? latin1ToUtf8(std::string_view(s).substr(1, s.size() - 2)) : std::string();
}

std::string Texts::find(const std::string& name) const { return unquote(scanAssignment(source_, name)); }

} // namespace ocim
