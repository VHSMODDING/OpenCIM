// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace ocim {
// Continuous separation of two sampled hull centre lines on the water plane.
// stopBelow permits an early exit when only a clearance test is needed.
inline float waterHullDistance(const std::vector<Vec3>& a, const std::vector<Vec3>& b, float stopBelow = 0, float relevant = 1e30f) {
    if (a.empty() || b.empty()) return 1e30f;
    const float bound = stopBelow > 0 ? std::min(stopBelow,relevant) : relevant;
    if (bound < 1e20f) {
        const auto bounds = [](const auto& points) {
            float x0=points.front().x,x1=x0,z0=points.front().z,z1=z0;
            for (auto p : points) { x0=std::min(x0,p.x); x1=std::max(x1,p.x); z0=std::min(z0,p.z); z1=std::max(z1,p.z); }
            return std::array<float,4>{x0,x1,z0,z1};
        };
        const auto x=bounds(a),y=bounds(b);
        const float dx=std::max({0.0f,x[0]-y[1],y[0]-x[1]}),dz=std::max({0.0f,x[2]-y[3],y[2]-x[3]});
        if (dx*dx+dz*dz >= bound*bound) return bound;
    }
    const auto cross = [](Vec3 u, Vec3 v) { return u.x*v.z-u.z*v.x; };
    const auto point = [](Vec3 p, Vec3 x, Vec3 y) {
        const Vec3 d = y-x;
        const float span = d.x*d.x+d.z*d.z;
        const float t = span > 0 ? std::clamp(((p.x-x.x)*d.x+(p.z-x.z)*d.z)/span,0.0f,1.0f) : 0;
        const Vec3 v = p-(x+d*t);
        return v.x*v.x+v.z*v.z;
    };
    float best = 1e30f;
    for (std::size_t i = 0; i < std::max(std::size_t{1},a.size()-1); ++i)
        for (std::size_t j = 0; j < std::max(std::size_t{1},b.size()-1); ++j) {
            const auto x = a[i], y = a[std::min(i+1,a.size()-1)];
            const auto u = b[j], v = b[std::min(j+1,b.size()-1)];
            const Vec3 r = y-x, s = v-u;
            const float divisor = cross(r,s);
            if (std::abs(divisor) > 1e-6f) {
                const float t = cross(u-x,s)/divisor, q = cross(u-x,r)/divisor;
                if (t >= 0 && t <= 1 && q >= 0 && q <= 1) return 0;
            }
            best = std::min({best,point(x,u,v),point(y,u,v),point(u,x,y),point(v,x,y)});
            if (best < stopBelow*stopBelow) return std::sqrt(best);
        }
    return std::sqrt(best);
}
} // namespace ocim
