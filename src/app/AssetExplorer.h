// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "render/TextureCache.h"
#include "vfs/Vfs.h"

#include <SDL3/SDL_audio.h>

#include <optional>
#include <string>
#include <vector>

namespace ocim {

/// Window that lists and previews the game's files.
class AssetExplorer {
public:
    AssetExplorer(const Vfs& vfs, TextureCache& textures);
    ~AssetExplorer();
    AssetExplorer(const AssetExplorer&) = delete;
    AssetExplorer& operator=(const AssetExplorer&) = delete;

    /// What the user asked the main view to open this frame.
    struct Request { std::string mesh, map; };
    Request draw(bool* open);

private:
    void refilter();
    void select(const Vfs::File& file);
    void drawPreview(Request& request);
    void playWave(const std::string& path);
    void stopAudio();

    const Vfs& vfs_;
    TextureCache& textures_;
    char filter_[128] = "";
    std::vector<const Vfs::File*> shown_;
    const Vfs::File* selected_ = nullptr;
    std::string text_;    ///< text content, hex dump or description of the selection
    bool monospace_ = false;
    SDL_AudioStream* audio_ = nullptr;
};

} // namespace ocim
