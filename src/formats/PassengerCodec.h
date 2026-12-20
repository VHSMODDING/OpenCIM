// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedPassenger.h"
#include "core/ByteReader.h"
#include <cmath>
namespace ocim {
inline SavedPassenger readPassenger(ByteReader& r,std::uint32_t version=1) {
    SavedPassenger p;
    auto& c=p.ride;
    c.citizen=r.u32(); c.start=r.u32(); c.target=r.u32(); c.timer=r.f32();
    c.planned=r.u8(); c.going=r.u8(); c.tries=r.u8(); r.skip(1);
    for(auto& stop:c.plan) stop=r.u8();
    p.line=r.u32(); p.vehicle=r.u32(); p.stop=r.u32(); p.destination=r.u32();
    p.kind=r.u8(); p.paid=r.u8(); p.restPaid=r.u8(); const auto legs=r.u8(); p.since=r.f32();
    if(!std::isfinite(c.timer) || c.planned>8 || c.going>5 || p.kind>=7 || p.paid>31 || p.restPaid>31 || legs>3 || !std::isfinite(p.since) || p.since<0)
        throw FormatError("grid: invalid passenger state");
    for(const auto stop:c.plan) if(stop>5) throw FormatError("grid: invalid passenger plan");
    for(unsigned i=0;i<legs;++i) p.rest.push_back({r.u32(),r.u32(),r.u32()});
    if(version>=2) {
        const auto flags=r.u32();
        if(flags&~7u) throw FormatError("grid: invalid passenger transition flags");
        p.pendingArrival=flags&1; p.arrivalHeld=flags&4; p.arrivalDelay=r.f32();
        if(!std::isfinite(p.arrivalDelay) || p.arrivalDelay<0 || (!p.pendingArrival && (p.arrivalDelay!=0 || p.arrivalHeld || (flags&2))))
            throw FormatError("grid: invalid passenger arrival delay");
        const auto point=[&]() {
            std::array<float,3> value{r.f32(),r.f32(),r.f32()};
            for(const float coordinate:value) if(!std::isfinite(coordinate)) throw FormatError("grid: invalid passenger point");
            return value;
        };
        if(flags&2) p.arrivalFrom=point();
        const auto walks=r.u32();
        if(walks>r.remaining()/48) throw FormatError("grid: truncated passenger walks");
        for(std::uint32_t i=0;i<walks;++i) {
            SavedPassenger::Walk walk;
            walk.walked=r.f32(); walk.length=r.f32(); walk.speed=r.f32(); walk.delay=r.f32();
            const auto stairs=r.u32(); walk.stairs=stairs!=0;
            const auto points=r.u32();
            if(stairs>1 || points<2 || points>r.remaining()/12 || !std::isfinite(walk.walked) || walk.walked<0 ||
               !std::isfinite(walk.length) || walk.length<0 || walk.walked>walk.length ||
               !std::isfinite(walk.speed) || walk.speed<=0 || !std::isfinite(walk.delay) || walk.delay<0)
                throw FormatError("grid: invalid passenger walk");
            for(std::uint32_t j=0;j<points;++j) walk.points.push_back(point());
            p.walks.push_back(std::move(walk));
        }
    }
    return p;
}
template<class Writer> void writePassenger(Writer& w,const SavedPassenger& p,std::uint32_t version=2) {
    const auto& c=p.ride;
    w.u32(c.citizen); w.u32(c.start); w.u32(c.target); w.f32(c.timer);
    w.u8(c.planned); w.u8(c.going); w.u8(c.tries); w.u8(0);
    for(const auto stop:c.plan) w.u8(stop);
    w.u32(p.line); w.u32(p.vehicle); w.u32(p.stop); w.u32(p.destination);
    w.u8(p.kind); w.u8(p.paid); w.u8(p.restPaid); w.u8(static_cast<std::uint8_t>(p.rest.size())); w.f32(p.since);
    for(const auto& leg:p.rest) { w.u32(leg.line); w.u32(leg.from); w.u32(leg.to); }
    if(version>=2) {
        w.u32((p.pendingArrival?1u:0u)|(p.arrivalFrom?2u:0u)|(p.arrivalHeld?4u:0u)); w.f32(p.arrivalDelay);
        if(p.arrivalFrom) for(const float coordinate:*p.arrivalFrom) w.f32(coordinate);
        w.u32(static_cast<std::uint32_t>(p.walks.size()));
        for(const auto& walk:p.walks) {
            w.f32(walk.walked); w.f32(walk.length); w.f32(walk.speed); w.f32(walk.delay);
            w.u32(walk.stairs?1:0); w.u32(static_cast<std::uint32_t>(walk.points.size()));
            for(const auto& point:walk.points) for(const float coordinate:point) w.f32(coordinate);
        }
    }
}
}
