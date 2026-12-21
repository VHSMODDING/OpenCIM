// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedWorld.h"
#include "core/ByteReader.h"
#include <cmath>
#include <unordered_set>
namespace ocim {
inline SavedWorld readWorld(ByteReader& r, bool dynamicFlights = false) {
    SavedWorld out;
    const auto enabled=r.u32(); out.enabled=enabled!=0; out.nextId=r.u32();
    const auto low=r.u32(); out.randomState=std::uint64_t(low)|(std::uint64_t(r.u32())<<32);
    if(enabled>1 || !out.nextId || !out.randomState) throw FormatError("grid: invalid world state");
    const auto names=[&]() {
        std::vector<std::string> result;
        const auto count=r.u32();
        if(!count || count>r.remaining()/5) throw FormatError("grid: truncated world composition");
        for(std::uint32_t i=0;i<count;++i) {
            auto name=r.fixedString(r.u32());
            if(name.empty()) throw FormatError("grid: missing world model");
            result.push_back(std::move(name));
        }
        return result;
    };
    for(auto& compositions:out.compositions) {
        const auto count=r.u32();
        if(count>r.remaining()/9) throw FormatError("grid: truncated world models");
        for(std::uint32_t i=0;i<count;++i) compositions.push_back(names());
    }
    const auto count=r.u32();
    if(count>r.remaining()/48) throw FormatError("grid: truncated world vehicles");
    std::unordered_set<std::uint32_t> ids;
    const auto number=[&]() { const float value=r.f32(); if(!std::isfinite(value)) throw FormatError("grid: invalid world motion"); return value; };
    for(std::uint32_t i=0;i<count;++i) {
        SavedWorldVehicle v;
        v.id=r.u32(); const auto kind=r.u32(),phase=r.u32(),stand=r.u32();
        if(!v.id || v.id>=out.nextId || !ids.insert(v.id).second || kind>=4 || phase>1 || stand>1)
            throw FormatError("grid: invalid world vehicle identity");
        v.kind=static_cast<std::uint8_t>(kind); v.phase=static_cast<std::uint8_t>(phase); v.standAtEnd=stand!=0;
        v.units=names();
        const auto route=r.u32();
        if(!route || route>r.remaining()/52) throw FormatError("grid: invalid world route");
        v.route.resize(route);
        for(auto& key:v.route) for(auto& value:key) value=number();
        if (dynamicFlights) {
            const auto dynamicCount = r.u32();
            if ((dynamicCount && dynamicCount != route) || dynamicCount > r.remaining() / 8) throw FormatError("grid: invalid private flight route");
            for (std::uint32_t j = 0; j < dynamicCount; ++j) {
                const float length = number(), speed = number();
                if (length < 0 || speed < 0 || (length == 0) != (speed == 0) || (length > 0 && kind != 2))
                    throw FormatError("grid: invalid private flight segment");
                v.dynamicRoute.push_back({length, speed});
            }
        }
        const auto stops=r.u32();
        if(stops>r.remaining()/4) throw FormatError("grid: invalid world stops");
        for(std::uint32_t j=0;j<stops;++j) v.stops.push_back(number());
        v.nextStop=r.u32();
        for(float* value:{&v.s,&v.speed,&v.wait,&v.end,&v.climbBefore,&v.climbAfter}) *value=number();
        if(v.nextStop>v.stops.size() || v.speed<0 || v.climbBefore<0 || v.climbAfter<0)
            throw FormatError("grid: invalid world vehicle progress");
        out.vehicles.push_back(std::move(v));
    }
    return out;
}
template<class Writer> void writeWorld(Writer& w,const SavedWorld& state,bool dynamicFlights = false) {
    w.u32(state.enabled?1:0); w.u32(state.nextId);
    w.u32(static_cast<std::uint32_t>(state.randomState)); w.u32(static_cast<std::uint32_t>(state.randomState>>32));
    const auto names=[&](const auto& composition) {
        w.u32(static_cast<std::uint32_t>(composition.size()));
        for(const auto& name:composition) {
            w.u32(static_cast<std::uint32_t>(name.size()));
            for(char byte:name) w.u8(static_cast<std::uint8_t>(byte));
        }
    };
    for(const auto& compositions:state.compositions) {
        w.u32(static_cast<std::uint32_t>(compositions.size()));
        for(const auto& composition:compositions) names(composition);
    }
    w.u32(static_cast<std::uint32_t>(state.vehicles.size()));
    for(const auto& v:state.vehicles) {
        w.u32(v.id); w.u32(v.kind); w.u32(v.phase); w.u32(v.standAtEnd?1:0);
        names(v.units); w.u32(static_cast<std::uint32_t>(v.route.size()));
        for(const auto& key:v.route) for(float value:key) w.f32(value);
        if (dynamicFlights) {
            w.u32(static_cast<std::uint32_t>(v.dynamicRoute.size()));
            for (const auto& leg : v.dynamicRoute) { w.f32(leg[0]); w.f32(leg[1]); }
        }
        w.u32(static_cast<std::uint32_t>(v.stops.size()));
        for(float stop:v.stops) w.f32(stop);
        w.u32(v.nextStop);
        for(float value:{v.s,v.speed,v.wait,v.end,v.climbBefore,v.climbAfter}) w.f32(value);
    }
}
}
