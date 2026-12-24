// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/WaterSurface.h"
#include "formats/Timeline.h"
#include <doctest/doctest.h>
#include <algorithm>
#include <cmath>
#include <limits>

using namespace ocim;

namespace {
GridMap basin() {
    GridMap map;
    map.width = map.depth = 48;
    map.cells.assign(std::size_t(map.width) * map.depth, {-1100, 0x2000});
    return map;
}
float energy(const WaterSurface& surface) {
    float sum = 0;
    for (const auto& p : surface.pixels()) sum += p[0] * p[0] + p[1] * p[1] + p[2] * p[2];
    return sum;
}
}

TEST_SUITE("water") {
TEST_CASE("water profiles follow connected bodies and survive grid and timeline round trips") {
    auto map = basin();
    for (std::uint32_t z = 0; z < map.depth; ++z) map.cells[std::size_t(z) * map.width + 24].attributes = 0;
    CHECK_FALSE(map.setWaterKind(-1, 0, GridMap::WaterKind::Lake));
    CHECK_FALSE(map.setWaterKind(24, 0, GridMap::WaterKind::Lake));
    REQUIRE(map.setWaterKind(4, 4, GridMap::WaterKind::Lake));
    CHECK_FALSE(map.setWaterKind(4, 4, GridMap::WaterKind::Lake));
    CHECK(map.waterKind(0) == GridMap::WaterKind::Lake);
    CHECK(map.waterKind(25) == GridMap::WaterKind::River);
    const auto saved = GridMap::parse(map.write());
    CHECK(saved.waterKinds == map.waterKinds);
    CHECK(saved.cells[0].attributes == 0x2000);

    Timeline timeline;
    Timeline::Action action;
    action.type = Timeline::WaterProfile;
    action.item.x = 30; action.item.z = 10; action.value = 2;
    Timeline::Changes changes; changes.lone = true; changes.actions.push_back(action);
    Timeline::Day day; day.day = 1; day.groups.push_back(changes);
    timeline.days.push_back(day);
    const auto loaded = Timeline::parse(timeline.write());
    loaded.apply(map, 1, 1);
    CHECK(map.waterKind(25) == GridMap::WaterKind::Sea);
    CHECK(map.waterKind(0) == GridMap::WaterKind::Lake);
    CHECK(GridMap::parse(map.write()).waterKinds == map.waterKinds);
    auto invalid = timeline; invalid.days[0].groups[0].actions[0].value = 3;
    CHECK_THROWS_AS(Timeline::parse(invalid.write()), FormatError);

    // Unknown versions are skipped; a corrupt known profile is rejected.
    auto bytes = saved.write();
    const std::array<std::uint8_t, 4> tag{0x0b, 0x57, 0x43, 0x4f};
    const auto it = std::search(bytes.begin(), bytes.end(), tag.begin(), tag.end());
    REQUIRE(it != bytes.end());
    const auto offset = static_cast<std::size_t>(it - bytes.begin());
    auto bad = bytes; bad[offset + 20] = 3;
    CHECK_THROWS_AS(GridMap::parse(bad), FormatError);
    bad = bytes; bad[offset + 8] = 2;
    CHECK(GridMap::parse(bad).waterKinds.empty());
}

TEST_CASE("open water swell fades near banks, in shallow water and in sheltered canals") {
    auto map = basin();
    WaterSurface water;
    water.reset(map);
    const int centre = 24 * water.width() + 24;
    CHECK(water.openWater()[centre] == 1);
    map.cells[24 * map.width + 24].height = -330;
    water.terrain(map);
    CHECK(water.openWater()[centre] < 0.05f);
    map = basin();
    for (std::uint32_t z = 0; z < map.depth; ++z) {
        map.cells[z * map.width + 20].attributes = 0;
        map.cells[z * map.width + 28].attributes = 0;
    }
    water.terrain(map);
    CHECK(water.openWater()[centre] == 0);
    CHECK(water.openWater()[centre + 5] == 0);
    CHECK(water.openWater()[centre + 18] > 0);
}

TEST_CASE("wind responds to channel width, bank edits and weather") {
    auto map = basin();
    WaterSurface open, canal, calm;
    open.reset(map);
    calm.reset(map);
    for (std::uint32_t z = 0; z < map.depth; ++z)
        for (std::uint32_t x = 0; x < map.width; ++x)
            if (x < 21 || x >= 27) map.cells[z * map.width + x].attributes = 0;
    canal.reset(map);
    const auto middle = 24 * open.width() + 24;
    CHECK(canal.exposure()[middle] < 0.25f * open.exposure()[middle]);
    for (int frame = 0; frame <= 300; ++frame) {
        open.advance(frame / 30.0f, {}, 1);
        canal.advance(frame / 30.0f, {}, 1);
        calm.advance(frame / 30.0f, {}, 0);
    }
    CHECK(energy(calm) == 0);
    CHECK(energy(canal) > 0);
    // Compare mean squared height over the same central strip.
    float inside = 0, outside = 0;
    for (int z = 8; z < 40; ++z) for (int x = 21; x < 27; ++x) {
        const auto i = z * open.width() + x;
        inside += canal.pixels()[i][0] * canal.pixels()[i][0];
        outside += open.pixels()[i][0] * open.pixels()[i][0];
    }
    CHECK(inside < 0.15f * outside);
    open.terrain(map);
    CHECK(open.exposure() == canal.exposure());
}

TEST_CASE("wind and hull pressure conserve volume in a closed basin with variable depth") {
    auto map = basin();
    for (std::uint32_t z = 0; z < map.depth; ++z) map.cells[z * map.width + 1].height = -325;
    WaterSurface water;
    water.reset(map);
    std::array<WaterSurface::Boat, 1> boats{{{9, 60, 0, 1}}};
    for (int frame = 0; frame <= 300; ++frame) {
        boats[0][1] += 0.15f;
        water.advance(frame / 30.0f, boats, 3.5f);
    }
    double sum = 0;
    for (const auto& pixel : water.pixels()) sum += pixel[0];
    CHECK(std::abs(sum) < 0.0001);
    CHECK(energy(water) > 0.001f);
}

TEST_CASE("boat disturbances propagate persist and dissipate without crossing a dry bank") {
    auto map = basin();
    for (std::uint32_t z = 0; z < map.depth; ++z) map.cells[std::size_t(z) * map.width + 24].attributes = 0;
    WaterSurface water; water.reset(map);
    water.advance(0, {});
    std::array<WaterSurface::Boat, 1> boats{{{42, 60, 0, 1}}};
    for (int step = 1; step <= 30; ++step) {
        boats[0][1] = 60 - step * 0.4f;
        water.advance(step / 30.0f, boats);
    }
    CHECK(energy(water) > 0.001f);
    float distant = 0;
    for (int step = 31; step <= 120; ++step) water.advance(step / 30.0f, {});
    for (int z = 0; z < water.depth(); ++z) for (int x = 0; x < water.width(); ++x) {
        const auto& p = water.pixels()[std::size_t(z) * water.width() + x];
        if (x >= 24) CHECK(p[0] == 0);
        if (x < 10) distant += std::abs(p[0]);
    }
    CHECK(distant > 0.001f);
    const float alive = energy(water);
    CHECK(alive > 0.001f); // no boat remains, the wake still lives
    for (int step = 121; step <= 1800; ++step) water.advance(step / 30.0f, {});
    CHECK(energy(water) < alive * 0.01f);
    for (const auto& p : water.pixels()) for (float v : p) CHECK(std::isfinite(v));
}

TEST_CASE("water fixed steps are independent of frame rate and repeated secondary views") {
    auto map = basin();
    WaterSurface slow, fast; slow.reset(map); fast.reset(map);
    std::array<WaterSurface::Boat, 12> boats;
    for (std::size_t i = 0; i < boats.size(); ++i) boats[i] = {12 + static_cast<float>(i) * 10, 65, 0, 1};
    slow.advance(0, {}); fast.advance(0, {});
    for (int frame = 1; frame <= 60; ++frame) slow.advance(frame / 30.0f, boats);
    for (int frame = 1; frame <= 120; ++frame) {
        fast.advance(frame / 60.0f, boats);
        CHECK_FALSE(fast.advance(frame / 60.0f, boats));
    }
    CHECK(fast.pixels() == slow.pixels());
    const auto i = std::size_t(22) * fast.width() + 41;
    CHECK(fast.pixels()[i][3] > 0); // twelfth boat also injects foam
    fast.advance(0, {});
    CHECK(energy(fast) == 0);
    CHECK_FALSE(fast.advance(std::numeric_limits<float>::quiet_NaN(), {}));
}

TEST_CASE("editing a bank removes waves and resetting a city removes its old water") {
    auto map = basin(); WaterSurface water; water.reset(map);
    water.advance(0, {});
    std::array<WaterSurface::Boat, 1> boats{{{60, 60, 0, 1}}};
    water.advance(0.2f, boats);
    CHECK(energy(water) > 0);
    for (auto& c : map.cells) c.attributes = 0;
    water.terrain(map);
    CHECK(energy(water) == 0);
    water.advance(0.4f, boats);
    CHECK(energy(water) == 0);
    water.reset({});
    CHECK(water.pixels().empty());
    CHECK_FALSE(water.advance(1, {}));
}

TEST_CASE("coarse water nodes cannot jump a narrow native embankment") {
    auto map = basin();
    map.width = 1536; map.depth = 24;
    map.cells.assign(std::size_t(map.width) * map.depth, {-1100, 0x2000});
    for (std::uint32_t z = 0; z < map.depth; ++z) map.cells[std::size_t(z) * map.width + 25].attributes = 0;
    WaterSurface water; water.reset(map);
    CHECK(water.width() <= 769);
    CHECK(water.spacing() == 6);
    water.advance(0, {});
    std::array<WaterSurface::Boat, 1> boats{{{48, 30, 0, 1}}};
    for (int step = 1; step <= 120; ++step) water.advance(step / 30.0f, step <= 15 ? std::span<const WaterSurface::Boat>(boats) : std::span<const WaterSurface::Boat>{});
    CHECK(energy(water) > 0);
    float farSide = 0;
    for (int z = 0; z < water.depth(); ++z) for (int x = 13; x < water.width(); ++x)
        farSide += std::abs(water.pixels()[std::size_t(z) * water.width() + x][0]);
    CHECK(farSide == 0);
}
}
