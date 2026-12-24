// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedWalker.h"
#include "formats/PassengerCodec.h"
#include <bit>
namespace ocim {
inline SavedWalker readWalker(ByteReader& r, bool carWalks = false, bool nativeRoutes = false) {
    const auto trip=readPassenger(r,1);
    SavedWalker out; out.trip=trip.ride; out.kind=trip.kind; out.used=trip.paid;
    out.journey=trip.rest; out.journeyPaid=trip.restPaid;
    const auto flags=r.u32();
    out.state=flags&7; out.phase=(flags>>3)&3; out.angry=flags&32;
    const bool validState = out.state == 1 || out.state == 3 || out.state == 5 || (carWalks && (out.state == 6 || out.state == 7));
    if((flags&~127u) || !validState || out.phase>2 || (out.state==3 && out.journey.empty()))
        throw FormatError("grid: invalid walker state");
    const auto bytes=r.u32(); out.model=r.fixedString(bytes);
    if(out.phase!=2 && out.model.empty()) throw FormatError("grid: missing walker model");
    const auto number=[&]() { const float value=r.f32(); if(!std::isfinite(value)) throw FormatError("grid: invalid walker coordinate"); return value; };
    if(flags&64) out.stopPoint=Vec3{number(),number(),number()};
    auto& p=out.person; p.citizen=out.trip.citizen;
    p.x=std::bit_cast<std::int32_t>(r.u32()); p.z=std::bit_cast<std::int32_t>(r.u32());
    p.dx=std::bit_cast<std::int32_t>(r.u32()); p.dz=std::bit_cast<std::int32_t>(r.u32());
    p.position={number(),number(),number()};
    for(float* field:{&p.yaw,&p.phase,&p.side,&p.waited,&p.age,&p.heading,&p.aimX,&p.aimZ}) *field=number();
    p.serial=r.u32(); const auto cells=r.u32();
    if(cells>r.remaining()/4 || p.waited<0 || p.age<0 || p.dx < -1 || p.dx>1 || p.dz < -1 || p.dz>1)
        throw FormatError("grid: invalid walking path");
    for(std::uint32_t i=0;i<cells;++i) p.path.push_back(r.u32());
    if (nativeRoutes) {
        const auto active = r.u32(), count = r.u32();
        if (active > 1 || count > r.remaining() / 12 || (!active && count))
            throw FormatError("grid: invalid retained native walking route");
        p.nativeRoute = active != 0;
        for (std::uint32_t i = 0; i < count; ++i) p.nativePath.push_back({number(), number(), number()});
    }
    return out;
}
template<class Writer> void writeWalker(Writer& w,const SavedWalker& out, bool nativeRoutes = false) {
    SavedPassenger trip; trip.ride=out.trip; trip.kind=out.kind; trip.paid=out.used;
    trip.rest=out.journey; trip.restPaid=out.journeyPaid;
    writePassenger(w,trip,1);
    w.u32(out.state|(std::uint32_t(out.phase)<<3)|(out.angry?32u:0u)|(out.stopPoint?64u:0u));
    w.u32(static_cast<std::uint32_t>(out.model.size()));
    for(const char byte:out.model) w.u8(static_cast<std::uint8_t>(byte));
    if(out.stopPoint) for(const float f:{out.stopPoint->x,out.stopPoint->y,out.stopPoint->z}) w.f32(f);
    const auto& p=out.person;
    for(const int field:{p.x,p.z,p.dx,p.dz}) w.u32(std::bit_cast<std::uint32_t>(static_cast<std::int32_t>(field)));
    for(const float f:{p.position.x,p.position.y,p.position.z,p.yaw,p.phase,p.side,p.waited,p.age,p.heading,p.aimX,p.aimZ}) w.f32(f);
    w.u32(p.serial); w.u32(static_cast<std::uint32_t>(p.path.size()));
    for(const auto cell:p.path) w.u32(cell);
    if (nativeRoutes) {
        w.u32(p.nativeRoute ? 1 : 0); w.u32(static_cast<std::uint32_t>(p.nativePath.size()));
        for (const auto point : p.nativePath) for (const float f : {point.x, point.y, point.z}) w.f32(f);
    }
}
}
