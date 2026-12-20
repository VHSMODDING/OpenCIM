// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "formats/SavedServices.h"
#include "formats/VehicleMotionCodec.h"
#include <bit>
#include <unordered_set>
namespace ocim {
inline SavedServices readServices(ByteReader& r, std::uint32_t version) {
    SavedServices out;
    const auto u64=[&]() { const auto low=r.u32(); return std::uint64_t(low)|(std::uint64_t(r.u32())<<32); };
    const auto number=[&]() { const float value=r.f32(); if(!std::isfinite(value)) throw FormatError("grid: invalid service state"); return value; };
    const auto flag=[&]() { const auto value=r.u32(); if(value>1) throw FormatError("grid: invalid service flag"); return value!=0; };
    const auto count=[&](std::size_t minimum) { const auto n=r.u32(); if(n>r.remaining()/minimum) throw FormatError("grid: truncated services"); return n; };
    out.clock=std::bit_cast<double>(u64()); out.fireClock=number(); out.nextCall=number();
    out.nextFire=r.u32(); out.fireRandom=u64(); out.serviceRandom=u64(); out.forced=flag();
    if(!std::isfinite(out.clock) || out.clock<0 || out.fireClock<0 || !out.nextFire || !out.fireRandom || !out.serviceRandom)
        throw FormatError("grid: invalid service clock");
    std::unordered_set<std::uint32_t> cars;
    for(auto n=count(24);n>0;--n) {
        SavedServices::Car car;
        car.id=r.u32(); car.model=r.fixedString(r.u32()); car.emergency=flag();
        car.tint={number(),number(),number()};
        if(car.id==0xffffffffu || car.model.empty() || !cars.insert(car.id).second || r.u32()!=0x4f435603) throw FormatError("grid: invalid service car");
        ByteReader motion(r.view(r.u32()));
        if(motion.u32()!=1) throw FormatError("grid: unsupported service motion");
        car.motion=readVehicleMotion(motion);
        out.cars.push_back(std::move(car));
    }
    for(auto n=count(28);n>0;--n) {
        SavedServices::Call call;
        call.car=r.u32(); call.base=r.u32(); call.target=r.u32(); call.duty=r.u32();
        call.age=number(); call.stopTime=number(); call.returning=flag();
        if(!cars.contains(call.car) || call.duty>10 || call.age<0) throw FormatError("grid: invalid service call");
        out.calls.push_back(call);
    }
    std::unordered_set<std::uint32_t> fires;
    for(auto n=count(88);n>0;--n) {
        SavedServices::Fire fire;
        fire.id=r.u32(); fire.building=r.u32(); fire.position={number(),number(),number()};
        fire.left=number(); fire.age=number(); fire.fighting=number(); fire.dispatched=flag();
        if(!fire.id || fire.id>=out.nextFire || !fires.insert(fire.id).second || fire.age<0) throw FormatError("grid: invalid fire");
        for(float& value:fire.station) value=number();
        for(auto k=count(56);k>0;--k) {
            VehicleMotion::Segment key; for(float& value:key) value=number();
            fire.waiting.emplace_back(key,number());
        }
        for(auto k=count(4);k>0;--k) {
            const auto id=r.u32(); if(!cars.contains(id)) throw FormatError("grid: invalid fire engine");
            fire.engines.push_back(id);
        }
        out.fires.push_back(std::move(fire));
    }
    for(auto n=count(4);n>0;--n) {
        const auto id=r.u32(); if(!cars.contains(id)) throw FormatError("grid: invalid returning engine");
        out.returning.push_back(id);
    }
    if(version>=2) {
        auto& runtime=out.runtime.emplace();
        runtime.hour=number(); runtime.citizensRandom=u64(); runtime.trafficRandom=u64(); runtime.transitRandom=u64();
        if(version>=3) {
            runtime.realisticTime=flag(); runtime.citizenDate=r.u32(); runtime.dayLength=number();
            if(runtime.dayLength<=0) throw FormatError("grid: invalid citizen day length");
        }
        if(runtime.hour<0 || runtime.hour>=24 || !runtime.citizensRandom || !runtime.trafficRandom || !runtime.transitRandom)
            throw FormatError("grid: invalid simulation runtime");
    }
    return out;
}
template<class Writer> void writeServices(Writer& w,const SavedServices& state) {
    const auto u64=[&](std::uint64_t value) { w.u32(static_cast<std::uint32_t>(value)); w.u32(static_cast<std::uint32_t>(value>>32)); };
    const auto count=[&](const auto& list) { w.u32(static_cast<std::uint32_t>(list.size())); };
    u64(std::bit_cast<std::uint64_t>(state.clock)); w.f32(state.fireClock); w.f32(state.nextCall);
    w.u32(state.nextFire); u64(state.fireRandom); u64(state.serviceRandom); w.u32(state.forced?1:0);
    count(state.cars);
    for(const auto& car:state.cars) {
        w.u32(car.id); count(car.model); for(char byte:car.model) w.u8(static_cast<std::uint8_t>(byte));
        w.u32(car.emergency?1:0); for(float value:{car.tint.x,car.tint.y,car.tint.z}) w.f32(value);
        writeVehicleMotion(w,car.motion);
    }
    count(state.calls);
    for(const auto& call:state.calls) {
        for(auto value:{call.car,call.base,call.target,call.duty}) w.u32(value);
        w.f32(call.age); w.f32(call.stopTime); w.u32(call.returning?1:0);
    }
    count(state.fires);
    for(const auto& fire:state.fires) {
        w.u32(fire.id); w.u32(fire.building);
        for(float value:{fire.position.x,fire.position.y,fire.position.z,fire.left,fire.age,fire.fighting}) w.f32(value);
        w.u32(fire.dispatched?1:0); for(float value:fire.station) w.f32(value);
        count(fire.waiting);
        for(const auto& [key,halt]:fire.waiting) { for(float value:key) w.f32(value); w.f32(halt); }
        count(fire.engines); for(auto id:fire.engines) w.u32(id);
    }
    count(state.returning); for(auto id:state.returning) w.u32(id);
    if(state.runtime) {
        const auto& runtime=*state.runtime;
        w.f32(runtime.hour); u64(runtime.citizensRandom); u64(runtime.trafficRandom); u64(runtime.transitRandom);
        w.u32(runtime.realisticTime?1:0); w.u32(runtime.citizenDate); w.f32(runtime.dayLength);
    }
}
}
