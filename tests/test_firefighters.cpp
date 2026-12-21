// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/FirefighterModel.h"
#include <doctest/doctest.h>
#include <algorithm>
#include <cmath>

using namespace ocim;

TEST_SUITE("firefighters") {
TEST_CASE("crew poses keep consistent topology, adult proportions and a nozzle on the model") {
    const WalkCycle crew = FirefighterModel::make();
    REQUIRE(crew.frames.size() == FirefighterModel::kWalkFrames + FirefighterModel::kDeployFrames + FirefighterModel::kWorkFrames);
    REQUIRE_FALSE(crew.mesh.mesh.indices.empty());
    CHECK(crew.mesh.boundsMin.y >= -0.001f);
    CHECK(crew.mesh.boundsMax.y > 1.8f);
    CHECK(crew.mesh.boundsMax.y < 2.0f);
    const auto count = crew.mesh.mesh.vertices.size();
    for (auto index : crew.mesh.mesh.indices) REQUIRE(index < count);
    for (unsigned frame = 0; frame < crew.frames.size(); ++frame) {
        const auto& vertices = crew.frames[frame];
        REQUIRE(vertices.size() == count);
        const Vec3 tip = FirefighterModel::nozzle(frame);
        float nearest = 1000;
        bool finite = true, normals = true, contained = true;
        for (const Vertex& v : vertices) {
            finite &= std::isfinite(v.position.x) && std::isfinite(v.position.y) && std::isfinite(v.position.z);
            normals &= std::abs(length(v.normal) - 1) < 0.001f;
            const auto lo = crew.mesh.boundsMin, hi = crew.mesh.boundsMax;
            contained &= v.position.x >= lo.x && v.position.y >= lo.y && v.position.z >= lo.z &&
                         v.position.x <= hi.x && v.position.y <= hi.y && v.position.z <= hi.z;
            nearest = std::min(nearest, length(v.position - tip));
        }
        CHECK(finite);
        CHECK(normals);
        CHECK(contained);
        CHECK(nearest < 0.035f);
    }
}

TEST_CASE("crews lower their arms into a hose stance and keep their boots planted while spraying") {
    const auto crew = FirefighterModel::make();
    const unsigned work = FirefighterModel::kWalkFrames + FirefighterModel::kDeployFrames;
    const Vec3 walking = FirefighterModel::nozzle(0), working = FirefighterModel::nozzle(work);
    CHECK(working.z < walking.z - 0.3f);
    CHECK(working.y > walking.y + 0.2f);
    float biggestStep = 0;
    for (unsigned frame = FirefighterModel::kWalkFrames; frame < work; ++frame) {
        biggestStep = std::max(biggestStep, length(FirefighterModel::nozzle(frame + 1) - FirefighterModel::nozzle(frame)));
    }
    CHECK(biggestStep < 0.10f);
    const auto& first = crew.frames[work];
    float footMovement = 0, upperMovement = 0;
    for (unsigned frame = work + 1; frame < crew.frames.size(); ++frame) {
        for (std::size_t i = 0; i < first.size(); ++i) {
            const float distance = length(first[i].position - crew.frames[frame][i].position);
            if (first[i].position.y < 0.3f) footMovement = std::max(footMovement, distance);
            else upperMovement = std::max(upperMovement, distance);
        }
    }
    CHECK(footMovement < 0.0001f);
    CHECK(upperMovement > 0.01f);
    CHECK(upperMovement < 0.04f);
    CHECK(FirefighterModel::frame(0, false) == 0);
    CHECK(FirefighterModel::frame(0, true) == FirefighterModel::kWalkFrames);
    CHECK(FirefighterModel::frame(FirefighterModel::kDeploySeconds, true) == work);
    CHECK(FirefighterModel::frame(FirefighterModel::kDeploySeconds + FirefighterModel::kWorkSeconds, true) == work);
}
}
