// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/ParticleEffect.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace ocim {

namespace {

Vec3 turned(Vec3 v, float yaw) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    return {v.x * c + v.z * s, v.y, -v.x * s + v.z * c};
}

std::uint32_t mix(std::uint32_t a, std::uint32_t b, float t) {
    std::uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const float x = static_cast<float>((a >> shift) & 0xFF), y = static_cast<float>((b >> shift) & 0xFF);
        out |= static_cast<std::uint32_t>(std::lround(x + (y - x) * t)) << shift;
    }
    return out;
}

} // namespace

void ParticleField::setEffect(std::vector<EmitterDef> emitters) {
    clear();
    defs_ = std::move(emitters);
    flat_.clear();
    top_.clear();
    // Depth first, so that each carried emitter has its own index.
    const std::function<std::uint16_t(const EmitterDef&)> add = [&](const EmitterDef& def) {
        const auto index = static_cast<std::uint16_t>(flat_.size());
        flat_.push_back({&def, {}});
        std::vector<std::uint16_t> carried;
        for (const EmitterDef& c : def.carried)
            if (carried.size() < 2) carried.push_back(add(c)); // Live::carry has room for two
        flat_[index].carried = std::move(carried);
        return index;
    };
    for (const EmitterDef& def : defs_) top_.push_back(add(def));
}

void ParticleField::clear() {
    places_.clear();
    drawn_.clear();
}

void ParticleField::emit(Place& place, std::uint16_t emitter, Vec3 at, std::size_t count) {
    const EmitterDef& d = *flat_[emitter].def;
    // FUN_1005c3f0: a speed, an angle away from the direction at any bearing
    // round it, a life; the colours one of the ranges.
    const Vec3 axis = normalize(turned(d.direction, place.site.yaw));
    const Vec3 helper = std::abs(axis.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    const Vec3 u = normalize(cross(axis, helper)), w = cross(axis, u);
    for (std::size_t n = 0; n < count && place.live.size() < kMaxPerSite; ++n) {
        Live p;
        p.position = at;
        const float angle = range(d.minAngle, d.maxAngle), bearing = range(0, 2 * kPi);
        const Vec3 dir = axis * std::cos(angle) + (u * std::cos(bearing) + w * std::sin(bearing)) * std::sin(angle);
        p.velocity = dir * range(d.minSpeed, d.maxSpeed);
        p.life = range(d.minLife, d.maxLife);
        p.size = d.size;
        p.orient = range(d.minOrient, d.maxOrient);
        if (!d.colors.empty()) {
            const auto& c = d.colors[random_.below(static_cast<std::uint32_t>(d.colors.size()))];
            p.from = c.first;
            p.to = c.second;
        } else {
            p.from = p.to = 0xFFFFFFFF;
        }
        p.emitter = emitter;
        place.live.push_back(p);
    }
}

void ParticleField::update(const std::vector<Site>& sites, float seconds) {
    drawn_.clear();
    if (flat_.empty()) return;
    for (auto& [id, place] : places_) place.active = false;
    for (const Site& s : sites) {
        auto [it, added] = places_.try_emplace(s.id);
        Place& place = it->second;
        place.site = s;
        place.active = true;
        if (added) {
            place.sources.resize(top_.size());
            for (std::size_t i = 0; i < top_.size(); ++i) {
                const EmitterDef& d = *flat_[top_[i]].def;
                place.sources[i].clock = d.maxOn > 0 ? range(d.minOn, d.maxOn) : 0;
            }
        }
    }
    seconds = std::clamp(seconds, 0.0f, 0.25f); // a long pause does not throw everything at once
    for (auto it = places_.begin(); it != places_.end();) {
        Place& place = it->second;
        // The particles (FUN_1005c020): older, moved, slowed by the air and
        // pulled by their gravitation; those carrying emitters emit on the way.
        const std::size_t before = place.live.size();
        for (std::size_t i = 0; i < before; ++i) {
            Live& p = place.live[i];
            p.age += seconds;
            if (p.age >= p.life) continue;
            const EmitterDef& d = *flat_[p.emitter].def;
            p.position = p.position + p.velocity * seconds;
            p.velocity = p.velocity + (d.gravity - p.velocity * d.airResist) * seconds;
            const auto& carried = flat_[p.emitter].carried;
            for (std::size_t c = 0; c < carried.size(); ++c) {
                const EmitterDef& cd = *flat_[carried[c]].def;
                if (!cd.autoemit || cd.density <= 0) continue;
                place.live[i].carry[c] += seconds * cd.density;
                const auto count = static_cast<std::size_t>(place.live[i].carry[c]);
                place.live[i].carry[c] -= static_cast<float>(count);
                const Vec3 at = place.live[i].position;
                emit(place, carried[c], at, count); // may move the vector: use place.live[i] after
            }
        }
        std::erase_if(place.live, [](const Live& p) { return p.age >= p.life; });
        // The object's own emitters, while the place is there.
        if (place.active) {
            for (std::size_t i = 0; i < top_.size(); ++i) {
                const EmitterDef& d = *flat_[top_[i]].def;
                Source& src = place.sources[i];
                if (!d.autoemit || !d.visible) continue;
                if (d.maxOn > 0 || d.maxOff > 0) {
                    src.clock -= seconds;
                    if (src.clock <= 0) {
                        src.on = !src.on;
                        src.clock = src.on ? range(d.minOn, d.maxOn) : range(d.minOff, d.maxOff);
                    }
                }
                if (!src.on || d.density <= 0) continue;
                src.owed += seconds * d.density;
                const auto count = static_cast<std::size_t>(src.owed);
                src.owed -= static_cast<float>(count);
                emit(place, top_[i], place.site.position + turned(d.position, place.site.yaw), count);
            }
        }
        if (!place.active && place.live.empty()) {
            it = places_.erase(it);
            continue;
        }
        for (const Live& p : place.live) {
            const EmitterDef& d = *flat_[p.emitter].def;
            if (!d.visible) continue;
            const float grown = p.age < d.growFrom ? 1.0f : (std::min(p.age, d.growUntil) - d.growFrom) * d.growth + 1.0f;
            drawn_.push_back({p.position, p.size * grown, p.orient, mix(p.from, p.to, p.age / p.life), p.emitter});
        }
        ++it;
    }
}

} // namespace ocim
