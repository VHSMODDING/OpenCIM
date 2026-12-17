// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "audio/Mixer.h"

#include <doctest/doctest.h>

#include <cmath>

using namespace ocim;
using synthetic::Writer;

namespace {

/// A mono 16-bit WAV file that always holds the same value.
Bytes constantWav(float value, float seconds) {
    const auto samples = static_cast<std::uint32_t>(seconds * Mixer::kRate);
    Writer w;
    w.text("RIFF").u32(36 + samples * 2).text("WAVEfmt ").u32(16).u16(1).u16(1).u32(Mixer::kRate).u32(Mixer::kRate * 2).u16(2).u16(16);
    w.text("data").u32(samples * 2);
    for (std::uint32_t i = 0; i < samples; ++i) w.i16(static_cast<int>(std::lround(value * 32767)));
    return w.data;
}

/// Last sample after rendering for a while in small blocks.
float after(Mixer& m, float seconds) {
    std::vector<float> out(512 * Mixer::kChannels);
    for (int i = 0; i < static_cast<int>(seconds * Mixer::kRate / 512); ++i) m.render(out.data(), 512);
    return out.back();
}

} // namespace

TEST_SUITE("audio") {

TEST_CASE("sounds fade in, follow the volume and loop") {
    Mixer m;
    REQUIRE(m.play(0, constantWav(0.5f, 1), 0.1f));
    CHECK(after(m, 0.05f) < 0.4f);
    CHECK(after(m, 0.2f) == doctest::Approx(0.5f).epsilon(0.01));
    m.setVolume(0, 0.5f);
    CHECK(after(m, 0.05f) == doctest::Approx(0.25f).epsilon(0.01));
    // Equal levels add up to the same level during the cross-fade.
    for (int i = 0; i < 30; ++i) CHECK(after(m, 0.1f) == doctest::Approx(0.25f).epsilon(0.05));
}

TEST_CASE("channels are mixed, replaced and silenced") {
    Mixer m;
    REQUIRE(m.play(0, constantWav(0.25f, 2), 0.01f));
    REQUIRE(m.play(1, constantWav(0.5f, 2), 0.01f));
    CHECK(after(m, 0.1f) == doctest::Approx(0.75f).epsilon(0.01));
    REQUIRE(m.play(1, constantWav(-0.25f, 2), 0.01f));
    CHECK(after(m, 0.1f) == doctest::Approx(0).epsilon(0.01));
    REQUIRE(m.play(1, {}, 0.01f));
    CHECK(after(m, 0.1f) == doctest::Approx(0.25f).epsilon(0.01));
    CHECK_FALSE(m.play(0, Bytes{1, 2, 3, 4}, 0.01f));
    CHECK(after(m, 0.1f) == 0);
}

}
