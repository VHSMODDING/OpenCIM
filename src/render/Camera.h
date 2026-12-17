// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"

namespace ocim {

/// Orbits around a point on the ground.
struct Camera {
    Vec3 target;
    float yaw = 0;             ///< 0 looks towards -z, the top of the map
    float pitch = 0.855f;      ///< initial tilt set by the game's engine.script
    float distance = 150.0f;   ///< idem
    float fovY = 40.0f * kPi / 180.0f;
    float farPlane = 600.0f;

    Vec3 eye() const {
        return target + Vec3{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)} * distance;
    }
    Mat4 viewProjection(float aspect) const {
        return Mat4::perspective(fovY, aspect, std::max(0.5f, distance * 0.01f), farPlane) * Mat4::lookAt(eye(), target, {0, 1, 0});
    }
    /// Moves along the ground, relative to where the camera looks.
    void pan(float right, float forward) {
        target.x += std::cos(yaw) * right - std::sin(yaw) * forward;
        target.z += -std::sin(yaw) * right - std::cos(yaw) * forward;
    }
};

} // namespace ocim
