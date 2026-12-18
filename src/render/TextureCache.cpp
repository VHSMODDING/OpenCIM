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

GLuint TextureCache::vehiclePaint(const std::string& diffuse, const std::string& specular, bool infer) {
    const std::string key = "vehicle-paint:" + Vfs::normalise(diffuse) + ":" + Vfs::normalise(specular) + (infer ? ":inferred" : ":authored");
    if (const auto it = textures_.find(key); it != textures_.end())
        return it->second.id == white_.id ? 0 : it->second.id;
    try {
        const DdsImage image = DdsImage::parse(vfs_.read(diffuse));
        Bytes pixels = image.toRgba();
        if (image.format == DdsImage::Format::Dxt5 || image.format == DdsImage::Format::Bgra8) {
            // On many cars the material is opaque even though its diffuse
            // texture contains an explicit paint mask (white = paint).
            bool masked = false, painted = false;
            for (std::size_t i = 3; i < pixels.size(); i += 4) {
                masked |= pixels[i] < 128;
                painted |= pixels[i] > 128;
            }
            if (masked && painted) return get(diffuse).id;
        }
        if (!infer || specular.empty() || !vfs_.exists(specular)) {
            textures_[key] = white_;
            return 0;
        }
        const DdsImage spec = DdsImage::parse(vfs_.read(specular));
        const Bytes shine = spec.toRgba();
        const auto w = image.levels[0].width, h = image.levels[0].height;
        const auto sw = spec.levels[0].width, sh = spec.levels[0].height;
        const auto ramp = [](float lo, float hi, float value) {
            return std::clamp((value - lo) / (hi - lo), 0.0f, 1.0f);
        };
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
                const std::size_t j = (static_cast<std::size_t>(y * sh / h) * sw + x * sw / w) * 4;
                const float bright = std::max({pixels[i], pixels[i + 1], pixels[i + 2]});
                const float chroma = bright - std::min({pixels[i], pixels[i + 1], pixels[i + 2]});
                const float reflection = std::max({shine[j], shine[j + 1], shine[j + 2]});
                const float paintBlue = static_cast<float>(shine[j + 2]) - shine[j];
                // The original opaque car specular maps use a characteristic
                // blue-grey for painted metal (typically RGB 69, 84, 94).
                // Keep neutral chrome, dark rubber, bright glass and lights.
                const float mask = ramp(8, 35, reflection) * (1 - ramp(100, 175, reflection)) *
                                   ramp(8, 15, paintBlue) * (1 - ramp(13, 36, chroma)) * ramp(15, 38, bright);
                pixels[i + 3] = static_cast<std::uint8_t>(mask * pixels[i + 3]);
            }
        }
        Texture painted{0, static_cast<int>(w), static_cast<int>(h)};
        glGenTextures(1, &painted.id);
        glBindTexture(GL_TEXTURE_2D, painted.id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, painted.width, painted.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        gl::GenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (anisotropy_ > 1) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropy_);
        textures_[key] = painted;
        return painted.id;
    } catch (const std::exception& e) {
        log::warning("vehicle paint " + diffuse + ": " + e.what());
        textures_[key] = white_;
        return 0;
    }
}

GLuint TextureCache::buildingWindows(const std::string& specular) {
    const std::string key = "building-windows:" + Vfs::normalise(specular);
    if (const auto it = textures_.find(key); it != textures_.end())
        return it->second.id == white_.id ? 0 : it->second.id;
    try {
        const DdsImage image = DdsImage::parse(vfs_.read(specular));
        std::size_t level = 0;
        while (level + 1 < image.levels.size() && std::max(image.levels[level].width, image.levels[level].height) > 512) ++level;
        const auto w = image.levels[level].width, h = image.levels[level].height;
        const auto rgba = image.toRgba(level);
        const std::size_t count = static_cast<std::size_t>(w) * h;
        Bytes candidates(count), mask(count * 4, 0);
        for (std::size_t i = 0; i < count; ++i) {
            const auto* p = &rgba[i * 4];
            const auto lo = std::min({p[0], p[1], p[2]}), hi = std::max({p[0], p[1], p[2]});
            candidates[i] = lo >= 155 && hi - lo <= 45;
        }
        std::vector<std::size_t> pane;
        bool any = false;
        for (std::size_t i = 0; i < count; ++i) {
            if (!candidates[i]) continue;
            pane.clear();
            pane.push_back(i);
            candidates[i] = 0;
            for (std::size_t j = 0; j < pane.size(); ++j) {
                const std::size_t p = pane[j];
                const auto add = [&](std::size_t n) {
                    if (candidates[n]) {
                        candidates[n] = 0;
                        pane.push_back(n);
                    }
                };
                if (p % w) add(p - 1);
                if (p % w + 1 < w) add(p + 1);
                if (p >= w) add(p - w);
                if (p + w < count) add(p + w);
            }
            // Ignore specks and materials with an almost uniformly bright
            // specular map, such as metal cladding or a reflective roof.
            if (pane.size() < 3 || pane.size() > count / 5) continue;
            const auto seed = static_cast<std::uint8_t>((i * 2654435761u) >> 16);
            for (const std::size_t p : pane) {
                mask[p * 4] = 255;
                mask[p * 4 + 1] = seed;
                mask[p * 4 + 3] = 255;
            }
            any = true;
        }
        if (!any) {
            textures_[key] = white_;
            return 0;
        }
        Texture t{0, static_cast<int>(w), static_cast<int>(h)};
        glGenTextures(1, &t.id);
        glBindTexture(GL_TEXTURE_2D, t.id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, mask.data());
        gl::GenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        textures_[key] = t;
        return t.id;
    } catch (const std::exception& e) {
        log::warning("building windows " + specular + ": " + e.what());
        textures_[key] = white_;
        return 0;
    }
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
