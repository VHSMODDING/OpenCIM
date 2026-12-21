// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/ByteReader.h"
#include "formats/SavedAccidents.h"
#include <cmath>
#include <unordered_set>
namespace ocim {
inline SavedAccidents readAccidents(ByteReader& r) {
    SavedAccidents out;
    const auto u64 = [&] { const auto low = r.u32(); return std::uint64_t(low) | std::uint64_t(r.u32()) << 32; };
    const auto number = [&] {
        const float value = r.f32();
        if (!std::isfinite(value)) throw FormatError("grid: invalid accident state");
        return value;
    };
    const auto point = [&] { Vec3 p; p.x = number(); p.y = number(); p.z = number(); return p; };
    const auto count = [&](std::size_t size) {
        const auto n = r.u32();
        if (n > r.remaining() / size) throw FormatError("grid: truncated accidents");
        return n;
    };
    const auto vehicle = [&] {
        SavedAccidents::Vehicle v;
        v.kind = r.u32(); v.index = r.u32(); v.vehicle = r.u32();
        if (v.kind > SavedAccidents::Vehicle::Service) throw FormatError("grid: invalid wreck");
        return v;
    };
    const auto vehicles = [&](auto& list) { for (auto n = count(12); n > 0; --n) list.push_back(vehicle()); };
    out.next = r.u32(); out.random = u64(); out.trafficRandom = u64();
    if (!out.next || !out.random || !out.trafficRandom) throw FormatError("grid: invalid accident clock");
    std::unordered_set<std::uint32_t> ids;
    for (auto n = count(88); n > 0; --n) {
        SavedAccidents::Accident a;
        a.id = r.u32(); a.position = point();
        for (float& value : a.segment) value = number();
        a.halt = number(); a.age = number();
        const auto cleared = r.u32();
        if (!a.id || a.id >= out.next || !ids.insert(a.id).second || a.halt < 0 || a.age < 0 || cleared > 1) throw FormatError("grid: invalid accident");
        a.cleared = cleared != 0;
        vehicles(a.wrecks);
        for (auto k = count(24); k > 0; --k) {
            SavedAccidents::Unit u;
            u.duty = r.u32(); u.car = r.u32(); u.base = r.u32(); u.phase = r.u32(); u.after = number(); u.work = number();
            if (u.duty > 10 || u.phase > 4) throw FormatError("grid: invalid accident service");
            a.units.push_back(u);
        }
        out.accidents.push_back(std::move(a));
    }
    for (auto n = count(24); n > 0; --n) {
        SavedAccidents::Debris d;
        d.position = point(); d.left = number(); d.police = r.u32(); d.accident = r.u32();
        if (d.accident && !ids.contains(d.accident)) d.accident = 0;
        out.debris.push_back(d);
    }
    for (auto n = count(20); n > 0; --n) {
        SavedAccidents::Crash c;
        c.car = vehicle(); c.speed = number();
        vehicles(c.wrecks);
        out.crashes.push_back(std::move(c));
    }
    for (auto n = count(24); n > 0; --n) {
        SavedAccidents::Rest rest;
        rest.car = vehicle(); rest.position = point();
        out.rests.push_back(rest);
    }
    return out;
}

template <class Writer> void writeAccidents(Writer& w, const SavedAccidents& state) {
    const auto u64 = [&](std::uint64_t value) { w.u32(static_cast<std::uint32_t>(value)); w.u32(static_cast<std::uint32_t>(value >> 32)); };
    const auto count = [&](const auto& list) { w.u32(static_cast<std::uint32_t>(list.size())); };
    const auto point = [&](Vec3 p) { w.f32(p.x); w.f32(p.y); w.f32(p.z); };
    const auto vehicle = [&](const SavedAccidents::Vehicle& v) { w.u32(v.kind); w.u32(v.index); w.u32(v.vehicle); };
    const auto vehicles = [&](const auto& list) { count(list); for (const auto& v : list) vehicle(v); };
    w.u32(state.next); u64(state.random); u64(state.trafficRandom);
    count(state.accidents);
    for (const auto& a : state.accidents) {
        w.u32(a.id); point(a.position);
        for (const float value : a.segment) w.f32(value);
        w.f32(a.halt); w.f32(a.age); w.u32(a.cleared ? 1 : 0);
        vehicles(a.wrecks);
        count(a.units);
        for (const auto& u : a.units) {
            for (const auto value : {u.duty, u.car, u.base, u.phase}) w.u32(value);
            w.f32(u.after); w.f32(u.work);
        }
    }
    count(state.debris);
    for (const auto& d : state.debris) { point(d.position); w.f32(d.left); w.u32(d.police); w.u32(d.accident); }
    count(state.crashes);
    for (const auto& c : state.crashes) { vehicle(c.car); w.f32(c.speed); vehicles(c.wrecks); }
    count(state.rests);
    for (const auto& rest : state.rests) { vehicle(rest.car); point(rest.position); }
}
}
