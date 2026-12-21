// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "sim/Agent.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ocim {

/// A particle emitter as an object's script describes it
/// (new_particleEmitter, new_emittingParticleEmitter). The defaults are those
/// of the engine's constructor (GSystem.dll FUN_1005dcf0), the members those
/// the scripts may set (FUN_1005e550).
struct EmitterDef {
    Vec3 position, direction{0, 1, 0}; ///< in the object's own metres
    float minSpeed = 3, maxSpeed = 10;     ///< m/s
    float minAngle = 0, maxAngle = 0.5f;   ///< radians away from `direction`
    float minLife = 5, maxLife = 7;        ///< seconds
    float minOrient = 0, maxOrient = 2 * kPi; ///< turn of the picture, radians
    float size = 1;                        ///< particleSize, metres
    /// setParticleScale(rate, from, until): from `from` seconds of its life a
    /// particle grows by `rate` times its size each second, until `until`
    /// (FUN_1005c020).
    float growth = 0, growFrom = 0, growUntil = 1000;
    float airResist = 0.1f;                ///< share of the speed lost each second
    Vec3 gravity{0, -9.81f, 0};
    float density = 0;                     ///< particles a second
    bool additive = false;                 ///< particleBlend BLEND_ADDITIVE (2) or BLEND_ADDITIVE_ALPHA (4)
    /// addColorRange(birth, death), 0xAARRGGBB: each particle takes one pair
    /// and goes from the first to the second over its life.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> colors;
    std::string texture;
    /// The emitter works `minOnTime` to `maxOnTime` seconds, then rests
    /// `minOffTime` to `maxOffTime`; all 0: always on.
    float minOn = 0, maxOn = 0, minOff = 0, maxOff = 0;
    bool autoemit = false, visible = true;
    std::uint32_t conditions = 0; ///< the vehicle's state it works in (GRIDVEHICLE_CRASHED), 0: always
    /// Emitters each particle carries (the children of an emittingParticleEmitter).
    std::vector<EmitterDef> carried;
};

/// One particle, for drawing.
struct Particle {
    Vec3 position;
    float size = 1;          ///< half its width, metres
    float orient = 0;        ///< turn of its picture
    std::uint32_t color = 0; ///< 0xAARRGGBB now
    std::uint16_t emitter = 0; ///< index in ParticleField::emitters()
};

/// The particles of one kind of effect (the fire's) at several places: each
/// place runs the emitters of the effect, as the engine runs those of an
/// object's instances.
class ParticleField {
public:
    /// The emitters of the effect, those carried by particles included.
    void setEffect(std::vector<EmitterDef> emitters);
    bool empty() const { return defs_.empty(); }
    /// Where the effect stands now, by an id that stays the same; `yaw` turns
    /// it as a model placed there. Places no longer given stop emitting and
    /// fade out as their particles die.
    struct Site {
        std::uint32_t id = 0;
        Vec3 position;
        float yaw = 0;
    };
    void update(const std::vector<Site>& sites, float seconds);
    const std::vector<Particle>& particles() const { return drawn_; }
    /// Every emitter flattened, as Particle::emitter counts them.
    struct Flat {
        const EmitterDef* def = nullptr;
        std::vector<std::uint16_t> carried;
    };
    const std::vector<Flat>& emitters() const { return flat_; }
    void clear();

    /// The most particles a place keeps; beyond, no new one is made.
    static constexpr std::size_t kMaxPerSite = 8000;

private:
    struct Live {
        Vec3 position, velocity;
        float age = 0, life = 1, size = 1, orient = 0;
        std::uint32_t from = 0, to = 0;
        std::uint16_t emitter = 0;
        float carry[2] = {0, 0}; ///< what its carried emitters have still to emit
    };
    struct Source {
        bool on = true;
        float clock = 0, owed = 0;
    };
    struct Place {
        Site site;
        std::vector<Source> sources; ///< by top emitter
        std::vector<Live> live;
        bool active = true;
    };
    void emit(Place& place, std::uint16_t emitter, Vec3 at, std::size_t count);
    float range(float a, float b) { return a + (b - a) * random_.unit(); }

    std::vector<EmitterDef> defs_;
    std::vector<Flat> flat_;
    std::vector<std::uint16_t> top_; ///< emitters of the object itself
    std::unordered_map<std::uint32_t, Place> places_;
    std::vector<Particle> drawn_;
    Random random_{20261220};
};

} // namespace ocim
