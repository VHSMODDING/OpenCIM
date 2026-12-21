// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game/WalkCycle.h"

namespace ocim {

/// A dedicated crew model: walking poses followed by a braced hose stance.
/// All poses share topology, so they use the usual animated-person batches.
struct FirefighterModel {
    static constexpr unsigned kWalkFrames = 30, kDeployFrames = 12, kWorkFrames = 30;
    static constexpr float kWalkSeconds = 1.1f, kDeploySeconds = 0.45f, kWorkSeconds = 3.0f;
    static WalkCycle make();
    static unsigned frame(float seconds, bool working);
    /// Tip of the nozzle in model space, matching the selected mesh pose.
    static Vec3 nozzle(unsigned frame);
};

} // namespace ocim
