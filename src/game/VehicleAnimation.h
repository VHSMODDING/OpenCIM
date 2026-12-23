// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/ObjectMesh.h"
#include "vfs/Vfs.h"

#include <array>
#include <optional>
#include <cstdint>
#include <string>
#include <vector>

namespace ocim {

struct ObjectDef;

/// Two local axes selected by the low byte of each rotor vertex's colour.
struct RotorRig {
    struct Shaft { Vec3 pivot, axis; float radiansPerSecond = 0; };
    std::array<Shaft, 2> shafts{};
    std::string material;

    static std::optional<RotorRig> parse(std::string_view script);
};

/// The skeleton animation of a vehicle (this.loadSkeleton in its script),
/// computed once as still meshes: its doors opening and closing, or a loop
/// played all the time (`.playAnimation("default", speed, true)`, the steam
/// locomotive's wheels).
///
/// The engine plays the doors from the times of the script (FUN_101152a0):
/// opening from doorOpenStart over doorOpenLen in the first second at a stop,
/// open, then closing from doorCloseStart over doorCloseLen in the last
/// second; the second set (doorOpenStart2...) moves the doors of the other
/// side. Frame 0 is the rest pose, doors closed.
struct VehicleAnimation {
    static constexpr int kSteps = 6; ///< meshes for each opening and each closing
    ObjectMesh mesh;
    std::vector<std::vector<Vertex>> frames; ///< after frame 0: the rest pose is the mesh itself
    /// Local centres of the lower edges of the animated door leaves.
    std::vector<Vec3> tramSills;
    bool tramDoors = false; ///< select the opening side by the actual roadside stop
    bool adaptedTramDoors = false; ///< runtime door apertures on both sides of a native tram
    /// Native or adapted door sets (0 to 2), and the side each opens on:
    /// +1 the model's right (+x), -1 its left, 0 unknown.
    int sets = 0;
    std::array<int, 2> side{0, 0};
    /// A loop instead of doors: frames 1 to loopFrames, `loopSeconds` a turn.
    int loopFrames = 0;
    float loopSeconds = 1;

    /// None when the model has no skeleton or nothing to play.
    static std::optional<VehicleAnimation> load(const Vfs& vfs, const ObjectDef& def);

    /// The frame for a door set opening or closing, `fraction` 0 to 1 of the way.
    static std::uint16_t doorFrame(int set, bool closing, float fraction);
    /// The frame for doors standing open.
    static std::uint16_t openFrame(int set) { return doorFrame(set, false, 1); }
    std::uint16_t loopFrame(float seconds) const;
    std::size_t frameCount() const { return frames.size() + 1; }
};

} // namespace ocim
