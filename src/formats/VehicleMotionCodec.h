// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/VehicleMotion.h"
#include "core/ByteReader.h"
#include <cmath>
namespace ocim {
inline VehicleMotion readVehicleMotion(ByteReader& r) {
    const auto version=r.u32();
    if(version!=1 && version!=2) throw FormatError("grid: unsupported vehicle motion");
    VehicleMotion m;
    const auto path = [&](auto& out) {
        const auto n=r.u32();
        if (n > r.remaining()/52) throw FormatError("grid: truncated vehicle route");
        out.resize(n);
        for (auto& key:out) for(float& value:key) {
            value=r.f32();
            if(!std::isfinite(value)) throw FormatError("grid: invalid route geometry");
        }
    };
    path(m.path); path(m.route);
    m.at=r.u32(); m.planned=r.u32();
    const auto flags=r.u32();
    if(flags & ~63u) throw FormatError("grid: invalid vehicle motion flags");
    m.halted=flags&1; m.reversed=flags&2; m.throughTurn=flags&4;
    m.standing=flags&8; m.finishingService=flags&16; m.failing=flags&32;
    for(float* value:{&m.s,&m.speed,&m.halt,&m.waiting,&m.stalled,&m.age,&m.load,&m.timer,&m.exchange,&m.stood,&m.broken}) {
        *value=r.f32();
        if(!std::isfinite(*value)) throw FormatError("grid: invalid vehicle motion");
    }
    if(version==2) {
        const auto accident=r.u32();
        if(accident & ~3u) throw FormatError("grid: invalid accident flags");
        m.reckless=accident&1; m.crashed=accident&2;
        for(float* value:{&m.aside,&m.asideRear,&m.slide[0],&m.slide[1],&m.slide[2],&m.slideWay[0],&m.slideWay[1],&m.slideWay[2]}) {
            *value=r.f32();
            if(!std::isfinite(*value)) throw FormatError("grid: invalid accident motion");
        }
    }
    if(m.path.empty() || m.at>=m.path.size() || m.route.empty() || m.planned>m.route.size() || m.s<0 || m.speed<0 || m.stalled<0 || m.age<0 || m.broken<0)
        throw FormatError("grid: invalid vehicle route state");
    return m;
}
template<class Writer> void writeVehicleMotion(Writer& w,const VehicleMotion& m) {
    const auto chunk=w.open(0x4f435603);
    // Version 2 only for accidents: the others stay readable by earlier versions.
    const bool accident=m.reckless || m.crashed;
    w.u32(accident?2:1);
    const auto path=[&](const auto& p) { w.u32(static_cast<std::uint32_t>(p.size())); for(const auto& key:p) for(const float v:key) w.f32(v); };
    path(m.path); path(m.route); w.u32(m.at); w.u32(m.planned);
    w.u32((m.halted?1u:0u)|(m.reversed?2u:0u)|(m.throughTurn?4u:0u)|(m.standing?8u:0u)|(m.finishingService?16u:0u)|(m.failing?32u:0u));
    for(const float v:{m.s,m.speed,m.halt,m.waiting,m.stalled,m.age,m.load,m.timer,m.exchange,m.stood,m.broken}) w.f32(v);
    if(accident) {
        w.u32((m.reckless?1u:0u)|(m.crashed?2u:0u));
        for(const float v:{m.aside,m.asideRear,m.slide[0],m.slide[1],m.slide[2],m.slideWay[0],m.slideWay[1],m.slideWay[2]}) w.f32(v);
    }
    w.close(chunk);
}
}
