// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/WindowMask.h"
#include "render/TextureCache.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/Bmp.h"
#include "formats/Dds.h"

#include <algorithm>
#include <array>
#include <cmath>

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
        glBindTexture(t.target, t.id);
        glTexParameterf(t.target, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropy_);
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

const TextureCache::Texture& TextureCache::cube(const std::string& path) {
    const std::string key = "cube:" + Vfs::normalise(path);
    if (const auto it = textures_.find(key); it != textures_.end()) return it->second;
    Texture t = white_;
    try {
        const DdsImage img = DdsImage::parse(vfs_.read(path));
        if (!img.cubeMap || img.otherFaces.size() != 5) throw FormatError("not a cube map");
        t = Texture{0, static_cast<int>(img.levels[0].width), static_cast<int>(img.levels[0].height), GL_TEXTURE_CUBE_MAP};
        glGenTextures(1, &t.id);
        glBindTexture(GL_TEXTURE_CUBE_MAP, t.id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        const bool compressed = s3tc_ && (img.format == DdsImage::Format::Dxt1 || img.format == DdsImage::Format::Dxt5);
        std::size_t mips = img.levels.size();
        for (int face = 0; face < 6; ++face) {
            DdsImage one;
            one.format = img.format;
            one.levels = face == 0 ? img.levels : img.otherFaces[static_cast<std::size_t>(face - 1)];
            mips = std::min(mips, one.levels.size());
            const GLenum target = GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(face);
            for (std::size_t i = 0; i < one.levels.size(); ++i) {
                const auto& level = one.levels[i];
                const auto w = static_cast<GLsizei>(level.width), h = static_cast<GLsizei>(level.height);
                if (compressed) {
                    const GLenum format = img.format == DdsImage::Format::Dxt1 ? GL_COMPRESSED_RGBA_S3TC_DXT1_EXT : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
                    gl::CompressedTexImage2D(target, static_cast<GLint>(i), format, w, h, 0, static_cast<GLsizei>(level.data.size()), level.data.data());
                } else {
                    glTexImage2D(target, static_cast<GLint>(i), GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, one.toRgba(i).data());
                }
            }
        }
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mips) - 1);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, mips > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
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
        if (image.format == DdsImage::Format::Dxt3 || image.format == DdsImage::Format::Dxt5 || image.format == DdsImage::Format::Bgra8) {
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

GLuint TextureCache::array(const std::vector<std::string>& paths) {
    std::string key = "array:";
    for (const auto& path : paths) key += Vfs::normalise(path) + ";";
    if (const auto it = textures_.find(key); it != textures_.end()) return it->second.id;
    std::vector<DdsImage> images;
    std::uint32_t w = 1, h = 1;
    for (const auto& path : paths) {
        DdsImage image;
        try { image = DdsImage::parse(vfs_.read(path)); }
        catch (const std::exception& e) {
            log::warning("terrain material " + path + ": " + e.what());
            image.format = DdsImage::Format::Bgra8;
            image.levels.push_back({1, 1, Bytes(4, 255)});
        }
        w = std::max(w, image.levels[0].width);
        h = std::max(h, image.levels[0].height);
        images.push_back(std::move(image));
    }
    Texture t{0, static_cast<int>(w), static_cast<int>(h), GL_TEXTURE_2D_ARRAY};
    glGenTextures(1, &t.id);
    glBindTexture(t.target, t.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl::TexImage3D(t.target, 0, GL_RGBA8, t.width, t.height, static_cast<GLsizei>(images.size()), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    for (std::size_t layer = 0; layer < images.size(); ++layer) {
        const auto& image = images[layer];
        const int iw = static_cast<int>(image.levels[0].width), ih = static_cast<int>(image.levels[0].height);
        Bytes pixels = image.toRgba();
        if (iw != t.width || ih != t.height) {
            // Bilinear periodic resampling keeps small tiling textures smooth
            // when the material array also contains larger terrain images.
            Bytes scaled(static_cast<std::size_t>(w) * h * 4);
            for (int y = 0; y < t.height; ++y) for (int x = 0; x < t.width; ++x) {
                const float sx = (x + 0.5f) * iw / t.width - 0.5f, sy = (y + 0.5f) * ih / t.height - 0.5f;
                const int ix = static_cast<int>(std::floor(sx)), iy = static_cast<int>(std::floor(sy));
                const float fx = sx - ix, fy = sy - iy;
                const auto at = [&](int dx, int dy, int c) {
                    return pixels[(static_cast<std::size_t>((iy + dy + ih) % ih) * iw + (ix + dx + iw) % iw) * 4 + c];
                };
                for (int c = 0; c < 4; ++c) {
                    const float lo = at(0, 0, c) * (1 - fx) + at(1, 0, c) * fx;
                    const float hi = at(0, 1, c) * (1 - fx) + at(1, 1, c) * fx;
                    scaled[(static_cast<std::size_t>(y) * w + x) * 4 + c] = static_cast<std::uint8_t>(lo * (1 - fy) + hi * fy + 0.5f);
                }
            }
            pixels = std::move(scaled);
        }
        gl::TexSubImage3D(t.target, 0, 0, 0, static_cast<GLint>(layer), t.width, t.height, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    }
    gl::GenerateMipmap(t.target);
    glTexParameteri(t.target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(t.target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(t.target, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(t.target, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (maxAnisotropy_ > 1) glTexParameterf(t.target, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropy_);
    textures_[key] = t;
    return t.id;
}

GLuint TextureCache::signMask(const std::string& diffuse, const std::string& emission, SignProfile profile) {
    if (profile == SignProfile::None) return 0;
    const std::string key = "sign-mask:" + Vfs::normalise(diffuse) + ":" + Vfs::normalise(emission) + ":" + std::to_string(static_cast<int>(profile));
    if (const auto it = textures_.find(key); it != textures_.end()) return it->second.id == white_.id ? 0 : it->second.id;
    try {
        const DdsImage image = DdsImage::parse(vfs_.read(diffuse));
        std::size_t level = 0;
        // Tiny painted restaurant letters disappear when their atlas is
        // downsampled before masking. Keep those profiles at source detail.
        const unsigned limit = profile == SignProfile::Billboard || profile == SignProfile::AuthoredShop ? 512 : 1024;
        while (level + 1 < image.levels.size() && std::max(image.levels[level].width, image.levels[level].height) > limit) ++level;
        const auto w = image.levels[level].width, h = image.levels[level].height;
        const Bytes colour = image.toRgba(level);
        Bytes glow;
        std::uint32_t ew = 1, eh = 1;
        if (!emission.empty()) {
            const DdsImage lights = DdsImage::parse(vfs_.read(emission));
            glow = lights.toRgba();
            ew = lights.levels[0].width;
            eh = lights.levels[0].height;
        }
        Bytes mask(static_cast<std::size_t>(w) * h * 4, 0);
        bool any = false;
        for (std::uint32_t y = 0; y < h; ++y) for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
            Vec3 lit{};
            if (!glow.empty()) {
                const std::size_t j = (static_cast<std::size_t>(y * eh / h) * ew + x * ew / w) * 4;
                lit = Vec3{float(glow[j]), float(glow[j + 1]), float(glow[j + 2])} * (1.0f / 255);
            }
            const Vec3 texel = Vec3{float(colour[i]), float(colour[i + 1]), float(colour[i + 2])} * (1.0f / 255);
            const float coverage = ocim::signMask(profile, {(x + 0.5f) / w, (y + 0.5f) / h}, texel, lit);
            mask[i] = static_cast<std::uint8_t>(coverage * 255);
            mask[i + 3] = 255;
            any |= mask[i] != 0;
        }
        if (!any) { textures_[key] = white_; return 0; }
        Texture t{0, static_cast<int>(w), static_cast<int>(h)};
        glGenTextures(1, &t.id);
        glBindTexture(GL_TEXTURE_2D, t.id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, mask.data());
        gl::GenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        textures_[key] = t;
        return t.id;
    } catch (const std::exception& e) {
        log::warning("sign mask " + diffuse + ": " + e.what());
        textures_[key] = white_;
        return 0;
    }
}

// Bake the design once so mipmaps average both the lead and the coloured glass.
static std::array<std::uint8_t, 3> glassColour(float x, float y, bool rose) {
    using Colour = std::array<std::uint8_t, 3>;
    constexpr Colour blue{42, 75, 170}, azure{75, 149, 179}, wine{177, 42, 51};
    constexpr Colour amber{224, 149, 59}, pearl{236, 210, 154}, lead{15, 17, 26};
    if (rose) {
        const float r = std::hypot(x, y);
        const float angle = std::atan2(y, x);
        const float spoke = std::abs(std::sin(6 * angle));
        const float petal = r + 0.15f * (1 - spoke);
        if (std::abs(r - 0.22f) < 0.023f || std::abs(petal - 0.78f) < 0.02f ||
            (r > 0.22f && spoke * r < 0.085f)) return lead;
        if (r < 0.22f) return r < 0.12f ? pearl : wine;
        if (r > 0.90f) return wine;
        if (petal > 0.78f) return azure;
        if (petal > 0.71f) return amber;
        return std::cos(6 * angle) > 0 ? blue : wine;
    }
    // A ruby and gold border encloses a lattice of leaded diamonds.
    const float edge = std::abs(x);
    if (edge > 0.93f || std::abs(edge - 0.69f) < 0.035f) return lead;
    if (edge > 0.72f) return edge > 0.80f ? wine : amber;
    const float row = std::round(y);
    const float diamond = edge / 0.65f + 2 * std::abs(y - row);
    if (std::abs(diamond - 1) < 0.075f) return lead;
    if (diamond > 1) return blue;
    if (diamond < 0.28f) return pearl;
    if (diamond < 0.40f) return amber;
    return static_cast<int>(row) % 2 ? azure : wine;
}

GLuint TextureCache::buildingWindows(const std::string& specular, int threshold, WindowProfile profile) {
    const bool stained = profile == WindowProfile::Stained;
    const bool station = profile == WindowProfile::Station;
    const std::string key = (stained ? "stained-glass:" : station ? "station-windows:" : "building-windows:") + Vfs::normalise(specular) + ":" + std::to_string(threshold);
    if (const auto it = textures_.find(key); it != textures_.end())
        return it->second.id == white_.id ? 0 : it->second.id;
    try {
        const DdsImage image = DdsImage::parse(vfs_.read(specular));
        std::size_t level = 0;
        while (profile == WindowProfile::Building && level + 1 < image.levels.size() && std::max(image.levels[level].width, image.levels[level].height) > 512) ++level;
        const auto w = image.levels[level].width, h = image.levels[level].height;
        const auto rgba = image.toRgba(level);
        const std::size_t count = static_cast<std::size_t>(w) * h;
        auto inferred = buildingWindowCandidates(rgba, w, h, threshold);
        Bytes candidates = std::move(inferred.coverage), mask(count * 4, 0);
        const bool grains = inferred.grains;
        // Buckingham's authored atlas: only glazing, excluding the bright
        // balustrade, cornices, gate metal and stone window surrounds.
        if (toLower(specular).find("buckinghampalace") != std::string::npos) {
            constexpr int panes[][4] = {
                {23, 88, 42, 125}, {92, 88, 110, 125}, {159, 88, 178, 125}, {257, 88, 275, 125},
                {23, 178, 42, 213}, {92, 178, 110, 213}, {159, 178, 178, 213}, {257, 178, 275, 213},
                {23, 260, 45, 300}, {92, 260, 114, 300}, {159, 260, 181, 300}, {257, 260, 279, 300},
                {423, 57, 444, 73},
                {29, 461, 62, 483}, {153, 461, 186, 483}, {277, 461, 310, 483}, {401, 461, 434, 483},
                {29, 550, 62, 619}, {153, 550, 186, 619}, {277, 550, 310, 619}, {401, 550, 434, 619},
                {25, 702, 65, 816}, {149, 702, 189, 816}, {273, 702, 313, 816}, {397, 702, 437, 816},
                {685, 510, 714, 528}, {791, 510, 827, 532}, {864, 510, 886, 532},
                {685, 589, 715, 642}, {792, 589, 823, 657}, {866, 589, 888, 650},
                {682, 735, 720, 815}, {791, 719, 830, 822}, {864, 726, 889, 817},
                {906, 475, 938, 546}, {975, 475, 1007, 546},
                {29, 924, 63, 984}, {148, 924, 181, 984}
            };
            for (std::uint32_t y = 0; y < h; ++y) for (std::uint32_t x = 0; x < w; ++x) {
                const float ax = (x + 0.5f) * 1024 / w, ay = (y + 0.5f) * 1024 / h;
                const bool glass = std::any_of(std::begin(panes), std::end(panes), [&](const auto& rect) {
                    return ax >= rect[0] && ax < rect[2] && ay >= rect[1] && ay < rect[3];
                });
                if (!glass) candidates[static_cast<std::size_t>(y) * w + x] = 0;
            }
        }
        // Notre-Dame's rose glass is almost black in the specular atlas.
        // Read the diffuse atlas to retain the bright stone tracery and select
        // only dark glass inside the three authored circular atlas islands.
        constexpr float roses[][3] = {{0.871f, 0.071f, 0.057f}, {0.769f, 0.130f, 0.037f}, {0.054f, 0.734f, 0.034f}};
        const bool notreDame = toLower(specular).find("notredame") != std::string::npos;
        if (notreDame) {
            const std::string diffusePath = specular.substr(0, specular.size() - 6) + "_d.dds";
            const DdsImage diffuse = DdsImage::parse(vfs_.read(diffusePath));
            const Bytes glazing = diffuse.toRgba();
            const auto dw = diffuse.levels[0].width, dh = diffuse.levels[0].height;
            for (std::uint32_t y = 0; y < h; ++y) for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * w + x;
                for (const auto& rose : roses) {
                    const float dx = ((x + 0.5f) / w - rose[0]) / rose[2], dy = ((y + 0.5f) / h - rose[1]) / rose[2];
                    const std::size_t pixel = (static_cast<std::size_t>((y * dh + dh / 2) / h) * dw + (x * dw + dw / 2) / w) * 4;
                    if (dx * dx + dy * dy < 1.0f && std::max({glazing[pixel], glazing[pixel + 1], glazing[pixel + 2]}) < 85)
                        candidates[i] = 1;
                }
            }
        }
        // The large church atlas paints the whole rose disc white in the
        // specular map, including its leadwork; two smaller discs are stone.
        // Preserve the blue glazing from the original diffuse rose instead.
        const bool cathedral = Vfs::normalise(specular) == "metro/objects/buildings/cathedral/cathedral_s.dds";
        if (cathedral) {
            const DdsImage diffuse = DdsImage::parse(vfs_.read("metro/objects/buildings/cathedral/cathedral.dds"));
            const Bytes colour = diffuse.toRgba();
            const auto dw = diffuse.levels[0].width, dh = diffuse.levels[0].height;
            for (std::uint32_t y = 0; y < h; ++y) for (std::uint32_t x = 0; x < w; ++x) {
                const float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
                if (u < 0.56f || u > 0.83f || v < 0.33f || v > 0.58f) continue;
                const std::size_t i = static_cast<std::size_t>(y) * w + x;
                const std::size_t pixel = (static_cast<std::size_t>(y * dh / h) * dw + x * dw / w) * 4;
                const float dx = (u - 0.646f) / 0.081f, dy = (v - 0.410f) / 0.081f;
                candidates[i] = dx * dx + dy * dy < 1.0f && colour[pixel + 2] > colour[pixel] + 4;
            }
        }
        struct Pane {
            std::vector<std::size_t> texels;
            std::size_t x0, y0, x1, y1;
            std::size_t group;
        };
        std::vector<Pane> panes;
        std::vector<std::size_t> pane;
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
            std::size_t x0 = w, y0 = h, x1 = 0, y1 = 0;
            for (const std::size_t p : pane) {
                x0 = std::min<std::size_t>(x0, p % w);
                x1 = std::max<std::size_t>(x1, p % w);
                y0 = std::min<std::size_t>(y0, p / w);
                y1 = std::max<std::size_t>(y1, p / w);
            }
            // Grainy glass: the closed grains are the whole window, with
            // ragged edges. A window is a rectangle: fill its box when the
            // grains cover most of it (not two windows joined at a corner).
            if (profile == WindowProfile::Building && grains && pane.size() * 2 >= (x1 - x0 + 1) * (y1 - y0 + 1)) {
                pane.clear();
                for (std::size_t y = y0; y <= y1; ++y)
                    for (std::size_t x = x0; x <= x1; ++x) pane.push_back(y * w + x);
            }
            panes.push_back({pane, x0, y0, x1, y1, panes.size()});
        }
        // The panes of one window, apart only by a mullion (a few texels) and
        // side by side or one above the other, light together: they share a
        // middle. Windows stand further apart on the facades.
        const std::size_t mullion = std::max<std::size_t>(2, w / 170);
        const auto root = [&](std::size_t i) {
            while (panes[i].group != i) i = panes[i].group = panes[panes[i].group].group;
            return i;
        };
        const auto gap = [](std::size_t a0, std::size_t a1, std::size_t b0, std::size_t b1) {
            return b0 > a1 ? b0 - a1 - 1 : a0 > b1 ? a0 - b1 - 1 : 0;
        };
        const auto overlap = [](std::size_t a0, std::size_t a1, std::size_t b0, std::size_t b1) {
            const std::size_t lo = std::max(a0, b0), hi = std::min(a1, b1);
            return hi >= lo ? hi - lo + 1 : 0;
        };
        for (std::size_t a = 0; a < panes.size(); ++a)
            for (std::size_t b = a + 1; b < panes.size(); ++b) {
                const Pane &p = panes[a], &q = panes[b];
                const std::size_t gx = gap(p.x0, p.x1, q.x0, q.x1), gy = gap(p.y0, p.y1, q.y0, q.y1);
                if (gx > mullion || gy > mullion) continue;
                const std::size_t ox = overlap(p.x0, p.x1, q.x0, q.x1), oy = overlap(p.y0, p.y1, q.y0, q.y1);
                const std::size_t width = std::min(p.x1 - p.x0, q.x1 - q.x0) + 1, height = std::min(p.y1 - p.y0, q.y1 - q.y0) + 1;
                if (ox * 2 >= width || oy * 2 >= height) panes[root(a)].group = root(b);
            }
        std::vector<std::array<std::size_t, 4>> boxes(panes.size(), {w, h, 0, 0});
        for (std::size_t i = 0; i < panes.size(); ++i) {
            auto& box = boxes[root(i)];
            box = {std::min(box[0], panes[i].x0), std::min(box[1], panes[i].y0), std::max(box[2], panes[i].x1), std::max(box[3], panes[i].y1)};
        }
        for (std::size_t i = 0; i < panes.size(); ++i) {
            // Red: glass. Green: 255 for grainy glass (the shader leaves the
            // texture's frames and mullions out). Blue and alpha: the middle
            // of the window in the texture, so that it is lit or dark as a
            // whole (CityRenderer chooses by the room at that point).
            const auto& box = boxes[root(i)];
            const auto middleX = static_cast<std::uint8_t>(std::min<std::size_t>(255, ((box[0] + box[2] + 1) * 256) / (2 * w)));
            const auto middleY = static_cast<std::uint8_t>(std::min<std::size_t>(255, ((box[1] + box[3] + 1) * 256) / (2 * h)));
            const float width = box[2] - box[0] + 1, height = box[3] - box[1] + 1;
            const float rows = std::max(1.0f, std::round(height / width));
            for (const std::size_t p : panes[i].texels) {
                mask[p * 4] = 255;
                if (stained) {
                    const float x = p % w + 0.5f, y = p / w + 0.5f;
                    float dx = (2 * x - box[0] - box[2] - 1) / width;
                    float dy = (y - box[1]) * rows / height - 0.5f;
                    // Stone tracery splits a single rose into many islands.
                    bool radial = false;
                    const auto roseAt = [&](float cx, float cy, float radius) {
                        const float u = (x / w - cx) / radius, v = (y / h - cy) / radius;
                        if (u * u + v * v <= 1) {
                            dx = u;
                            dy = v;
                            radial = true;
                        }
                    };
                    if (cathedral) roseAt(0.646f, 0.410f, 0.081f);
                    if (notreDame) for (const auto& rose : roses) roseAt(rose[0], rose[1], rose[2]);
                    const auto colour = glassColour(dx, dy, radial);
                    std::copy(colour.begin(), colour.end(), mask.begin() + p * 4 + 1);
                    continue;
                }
                // Only inferred gaps need diffuse attenuation. Authored glass must
                // remain lit even when it is light grey in the diffuse atlas.
                mask[p * 4 + 1] = inferred.attenuatesDiffuse(p) ? 255 : 0;
                // Stations are always lit. Bake a stable tint into blue so
                // filtering across a frame never interpolates random room IDs.
                if (station) {
                    mask[p * 4 + 2] = (middleX * 73 + middleY * 157) % 256;
                    continue;
                }
                mask[p * 4 + 2] = middleX;
                mask[p * 4 + 3] = middleY;
            }
        }
        if (panes.empty()) {
            textures_[key] = white_;
            return 0;
        }
        if (station) smoothStationWindows(mask, w, h);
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
    t.binaryAlpha = img.format == DdsImage::Format::Dxt1;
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
