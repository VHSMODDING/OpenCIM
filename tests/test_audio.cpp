// SPDX-License-Identifier: GPL-3.0-or-later
#include "Synthetic.h"
#include "audio/Mixer.h"
#include "audio/Sirens.h"
#include "audio/SpatialSound.h"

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

TEST_CASE("ticket cues are spatial and a followed vehicle is heard once at any distance") {
    const ObjectDef::Sound fare{"ticket.wav", 0.6f, 50, 300};
    CHECK_FALSE(spatialGains(fare, {1000, 0, 0}, {}, 0));
    CHECK_FALSE(spatialGains(fare, {0, 300, 0}, {}, 0));
    const auto near = spatialGains(fare, {0, 0, 30}, {}, 0);
    REQUIRE(near);
    CHECK(near->left == doctest::Approx(0.6f));
    CHECK(near->right == doctest::Approx(0.6f));
    const auto right = spatialGains(fare, {150, 0, 0}, {}, 0);
    REQUIRE(right);
    CHECK(right->right > right->left);
    CHECK(right->right < near->right);
    const auto followed = spatialGains(fare, {1000, 0, 0}, {}, 0, true);
    REQUIRE(followed);
    CHECK(followed->left == doctest::Approx(0.6f));
    CHECK(followed->right == doctest::Approx(0.6f));
    const ObjectDef::Sound distant{"engine.wav", 1, 45, 1000};
    CHECK(spatialGains(distant, {0, 299, 0}, {}, 0));
    CHECK_FALSE(spatialGains(distant, {0, 300, 0}, {}, 0));
    CHECK(spatialGains(distant, {0, 1000, 0}, {}, 0, true));
    const ObjectDef::Sound close{"doors.wav", 1, 10, 60};
    CHECK(spatialGains(close, {0, 59, 0}, {}, 0));
    CHECK_FALSE(spatialGains(close, {0, 60, 0}, {}, 0));
}

TEST_CASE("regional emergency sirens produce distinct seamless stereo loops") {
    CHECK_FALSE(emergencySiren("france", Visit::None));
    const auto french = emergencySiren("france", Visit::Police);
    REQUIRE(french);
    for (const char* region : {"france", "england", "london", "newyork", "california",
                               "germany", "germany2", "ulm", "netherlands", "austria",
                               "finland", "russia", "japan", "custom"}) {
        for (const Visit duty : {Visit::Police, Visit::Injury, Visit::Fire}) {
            const auto pcm = emergencySiren(region, duty);
            REQUIRE(pcm);
            CHECK(pcm->frames >= 4 * Mixer::kRate);
            CHECK(pcm->samples.size() == pcm->frames * Mixer::kChannels);
            CHECK(pcm->samples.front() == 0);
            CHECK(pcm->samples.back() == 0);
            float peak = 0;
            for (float sample : pcm->samples) peak = std::max(peak, std::abs(sample));
            CHECK(peak > 0.1f);
            CHECK(peak < 0.5f);
        }
    }
    CHECK(french->samples != emergencySiren("france", Visit::Fire)->samples);
    CHECK(french->samples != emergencySiren("newyork", Visit::Police)->samples);
    CHECK(french->samples != emergencySiren("japan", Visit::Police)->samples);
    Mixer mixer;
    const auto voice = mixer.play3d(french, true, 0.5f, 0.5f, 1);
    REQUIRE(voice);
    after(mixer, 8);
    CHECK(mixer.playing(voice));
    mixer.stop(voice);
    CHECK_FALSE(mixer.playing(voice));
}

}
