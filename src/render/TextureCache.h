// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "render/Gl.h"
#include "game/Lighting.h"
#include "vfs/Vfs.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace ocim {

/// Uploads the game's DDS textures on first use and keeps them.
class TextureCache {
public:
    struct Texture {
        GLuint id = 0;
        int width = 0, height = 0;
        GLenum target = GL_TEXTURE_2D;
        bool binaryAlpha = false; ///< DXT1: transparent holes, not a continuous paint mask
    };

    explicit TextureCache(const Vfs& vfs);
    ~TextureCache();
    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    /// A missing or unreadable texture is logged once and replaced by white().
    const Texture& get(const std::string& path);
    /// Paint mask for opaque car materials. Uses the original alpha mask when
    /// present, otherwise derives one from the diffuse and specular maps.
    /// Returns zero if there is no reliable source for the mask.
    GLuint vehiclePaint(const std::string& diffuse, const std::string& specular, bool infer = true);
    /// R: sign pixels only; cached once, independent of animation time.
    GLuint signMask(const std::string& diffuse, const std::string& emission, SignProfile profile);
    /// Bright glass islands in a building's specular map, with a stable seed
    /// shared by each connected pane. Stained glass stores filtered colour
    /// instead of the seed. The result is cached, or zero on failure.
    GLuint buildingWindows(const std::string& specular, int threshold = 155, bool stained = false);
    /// Shared sampler for terrain materials; preserves mipmaps and anisotropy.
    GLuint array(const std::vector<std::string>& paths);
    const Texture& white() const { return white_; }
    /// A cube map (the game's textures/envmap.dds); white() if it cannot be read.
    const Texture& cube(const std::string& path);
    /// A picture made in memory (RGBA bytes), uploaded again when `revision` changes.
    const Texture& pixels(const std::string& key, int width, int height, const std::uint32_t* rgba, unsigned revision);
    /// Samples along slanted surfaces, 0 or 1 for none. Also changes the textures already loaded.
    void setAnisotropy(int samples);
    void clear();

private:
    Texture upload(const std::string& path) const;

    const Vfs& vfs_;
    bool s3tc_ = false;
    float anisotropy_ = 1, maxAnisotropy_ = 1;
    Texture white_;
    std::unordered_map<std::string, Texture> textures_;
    std::unordered_map<std::string, unsigned> revisions_; ///< of the pictures made in memory
};

} // namespace ocim
