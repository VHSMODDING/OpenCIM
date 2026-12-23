// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "game/ObjectCatalog.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace ocim {

struct SpatialGains { float left, right; };

constexpr float kWorldSoundDistance = 300.0f;

inline float sirenPitch(Vec3 velocity, Vec3 toListener, bool followed) {
    if (followed) return 1;
    const float approach = std::clamp(dot(velocity, normalize(toListener)), -40.0f, 40.0f);
    return 343.0f / (343.0f - approach);
}

/// Distance falloff and stereo placement, with a second listener following
/// one emitter. A followed emitter is heard once at the listener's centre.
inline std::optional<SpatialGains> spatialGains(const ObjectDef::Sound& sound, Vec3 at, Vec3 eye, float yaw, bool focused = false) {
    if (sound.volume <= 0 || sound.maxDistance <= 0) return std::nullopt;
    if (focused) return SpatialGains{sound.volume, sound.volume};
    const float range = std::min(sound.maxDistance, kWorldSoundDistance);
    const Vec3 delta = at - eye;
    const float distance = length(delta);
    if (distance >= range) return std::nullopt;
    float gain = sound.volume * std::clamp(sound.minDistance / std::max(distance, 0.01f), 0.0f, 1.0f);
    gain *= std::clamp((range - distance) / (range * 0.1f), 0.0f, 1.0f);
    const float flat = std::hypot(delta.x, delta.z);
    const float side = flat > 0.01f ? std::clamp((delta.x * std::cos(yaw) - delta.z * std::sin(yaw)) / flat, -1.0f, 1.0f) : 0.0f;
    const float angle = (side + 1) * kPi / 4;
    return SpatialGains{gain * std::cos(angle) * 1.41421356f, gain * std::sin(angle) * 1.41421356f};
}

// Match the spray threshold. Listen near the ground at the centre of
// the view, fading out as the camera rises to the city overview.
inline std::optional<SpatialGains> wetTyreGains(Vec3 position, Vec3 target, float yaw, float zoom,
                                                float speed, float wetness) {
    const float volume = 0.18f * std::clamp((wetness - 0.2f) / 0.8f, 0.f, 1.f)
                       * std::clamp((speed - 3.f) / 8.f, 0.f, 1.f)
                       * std::clamp((110.f - zoom) / 65.f, 0.f, 1.f);
    if (volume < 0.005f) return std::nullopt;
    return spatialGains({"", volume, 9.f, 36.f}, position, target, yaw);
}

} // namespace ocim
