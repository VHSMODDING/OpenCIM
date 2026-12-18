// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/TextureCache.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Bmp.h"
#include "formats/Dds.h"

#include <algorithm>

#ifndef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

namespace ocim {

TextureCache::TextureCache(const Vfs& vfs) : vfs_(vfs), s3tc_(gl::hasExtension("GL_EXT_texture_compression_s3tc")) {
    if (gl::hasExtension("GL_EXT_texture_filter_anisotropic")) {
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAnisotropy_);
        anisotropy_ = std::min(maxAnisotropy_, 8.0f); // the game's default setting
    }
    const std::uint32_t pixel = 0xFFFFFFFF;
    white_ = {0, 1, 1};
    glGenTextures(1, &white_.id);
    glBindTexture(GL_TEXTURE_2D, white_.id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
}

TextureCache::~TextureCache() {
    clear();
    glDeleteTextures(1, &white_.id);
}

void TextureCache::clear() {
    for (auto& [path, t] : textures_)
        if (t.id != white_.id) glDeleteTextures(1, &t.id);
    textures_.clear();
    revisions_.clear();
}

void TextureCache::setAnisotropy(int samples) {
    const float wanted = std::clamp(static_cast<float>(samples), 1.0f, maxAnisotropy_);
    if (wanted == anisotropy_) return;
    anisotropy_ = wanted;
    for (const auto& [path, t] : textures_) {
        if (t.id == white_.id) continue;
        glBindTexture(GL_TEXTURE_2D, t.id);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropy_);
    }
}

const TextureCache::Texture& TextureCache::get(const std::string& path) {
    const std::string key = Vfs::normalise(path);
    if (const auto it = textures_.find(key); it != textures_.end()) return it->second;
    Texture t = white_;
    try {
        t = upload(key);
    } catch (const std::exception& e) {
        log::warning("texture " + path + ": " + e.what());
    }
    return textures_[key] = t;
}

const TextureCache::Texture& TextureCache::pixels(const std::string& key, int width, int height, const std::uint32_t* rgba, unsigned revision) {
    Texture& t = textures_[key];
    if (t.id != 0 && revisions_[key] == revision && t.width == width && t.height == height) return t;
    if (t.id == 0) glGenTextures(1, &t.id);
    t.width = width;
    t.height = height;
    revisions_[key] = revision;
    glBindTexture(GL_TEXTURE_2D, t.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

TextureCache::Texture TextureCache::upload(const std::string& path) const {
    DdsImage img;
    if (extension(path) == ".bmp") {
        BmpImage bmp = BmpImage::parse(vfs_.read(path));
        for (std::size_t i = 0; i < bmp.rgba.size(); i += 4) std::swap(bmp.rgba[i], bmp.rgba[i + 2]);
        img.format = DdsImage::Format::Bgra8;
        img.levels.push_back({bmp.width, bmp.height, std::move(bmp.rgba)});
    } else {
        img = DdsImage::parse(vfs_.read(path));
    }
    Texture t{0, static_cast<int>(img.levels[0].width), static_cast<int>(img.levels[0].height)};
    glGenTextures(1, &t.id);
    glBindTexture(GL_TEXTURE_2D, t.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const bool compressed = s3tc_ && (img.format == DdsImage::Format::Dxt1 || img.format == DdsImage::Format::Dxt5);
    for (std::size_t i = 0; i < img.levels.size(); ++i) {
        const auto& level = img.levels[i];
        const auto mip = static_cast<GLint>(i);
        const auto w = static_cast<GLsizei>(level.width), h = static_cast<GLsizei>(level.height);
        if (compressed) {
            const GLenum format = img.format == DdsImage::Format::Dxt1 ? GL_COMPRESSED_RGBA_S3TC_DXT1_EXT : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
            gl::CompressedTexImage2D(GL_TEXTURE_2D, mip, format, w, h, 0, static_cast<GLsizei>(level.data.size()), level.data.data());
        } else {
            glTexImage2D(GL_TEXTURE_2D, mip, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.toRgba(i).data());
        }
    }
    bool mipmapped = img.levels.size() > 1;
    if (mipmapped) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(img.levels.size()) - 1);
    } else if (!compressed) {
        gl::GenerateMipmap(GL_TEXTURE_2D);
        mipmapped = true;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmapped ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (anisotropy_ > 1) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropy_);
    return t;
}

} // namespace ocim
