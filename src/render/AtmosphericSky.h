// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace ocim {

// Shared by the visible sky and water: the same cloud positions, palette and
// weather. Layered procedural clouds keep this a single fullscreen pass.
inline constexpr const char* kAtmosphericSky = R"glsl(
uniform vec3 uSkyZenith, uSkySun;
uniform float uCloudCover, uSkyMist, uSkyWind, uSkyStorm, uSkyPrecip;
float skyNoise(vec2 p) {
    float sum = 0.0, amplitude = 0.5333;
    for (int i = 0; i < 4; ++i) {
        sum += valueNoise(p) * amplitude;
        p = p * 2.03 + vec2(17.1, 9.2);
        amplitude *= 0.5;
    }
    return sum;
}
vec3 atmosphericSky(vec3 dir, bool details) {
    float h = max(dir.y, 0.0);
    float sunHeight = uSkySun.y;
    float night = 1.0 - smoothstep(-0.22, -0.04, sunHeight);
    float twilight = smoothstep(-0.20, -0.03, sunHeight) * (1.0 - smoothstep(0.08, 0.32, sunHeight));
    float facing = max(dot(dir, uSkySun), 0.0);
    float clear = 1.0 - smoothstep(0.28, 0.97, uCloudCover);
    float horizon = exp(-h * 5.0);
    vec3 dusk = mix(vec3(0.30, 0.16, 0.38), vec3(1.0, 0.42, 0.16), pow(facing, 4.0));
    vec3 upper = mix(uSkyZenith, vec3(0.13, 0.10, 0.25), twilight * 0.35 * clear);
    vec3 sky = mix(uFogColor, upper, pow(smoothstep(0.0, 0.72, h), 0.65));
    sky += dusk * twilight * horizon * clear * smoothstep(0.0, 0.09, h) * 0.65;
    // Broad forward scattering, with a small sun disc rather than a white blob.
    sky += uSunColor * (pow(facing, 900.0) * 2.5 + pow(facing, 12.0) * 0.10) * clear * (1.0 - night) * smoothstep(-0.02, 0.02, sunHeight);
    if (h > 0.0) {
        if (details) {
            float moon = max(dot(dir, -uSkySun), 0.0);
            float disc = smoothstep(0.99985, 0.99993, moon);
            sky += (vec3(0.65, 0.72, 0.85) * disc + vec3(0.06, 0.09, 0.16) * pow(moon, 180.0)) * night;
            vec2 cell = floor(dir.xz / (h + 0.25) * 420.0);
            float star = step(0.9965, hash12(cell)) * hash12(cell + 7.0);
            sky += vec3(0.75, 0.85, 1.0) * star * night * smoothstep(0.04, 0.25, h);
        }
        vec2 wind = vec2(0.008, 0.0045) * uWeatherTime * uSkyWind;
        // High, stretched wisps drift independently of the lower cumulus deck.
        vec2 high = dir.xz / (h + 0.20) * vec2(1.1, 4.5) + wind * 0.45;
        float wisps = smoothstep(0.48, 0.80, skyNoise(high));
        float veil = wisps * min(uCloudCover * 1.7, 0.42) * (1.0 - uSkyStorm * 0.8);
        vec3 highLight = uAmbient * 1.05 + uSunColor * 0.18 + dusk * twilight * 0.30;
        sky = mix(sky, highLight, veil * smoothstep(0.0, 0.12, h));
        vec2 p = dir.xz / (h + 0.10) * 1.45 + wind;
        float broad = skyNoise(p);
        float detail = valueNoise(p * 7.0 - wind * 0.2);
        float n = broad * 0.87 + detail * 0.13;
        float coverage = smoothstep(0.68 - uCloudCover * 0.58, 0.81 - uCloudCover * 0.54, n);
        coverage *= smoothstep(0.0, 0.12, uCloudCover) * smoothstep(0.0, 0.08, h);
        float thickness = smoothstep(0.28, 0.80, broad + uCloudCover * 0.22);
        float shade = (0.15 + 0.40 * uSkyPrecip + 0.20 * uSkyStorm) * thickness;
        vec3 cloud = uAmbient * (1.0 - shade) + uSunColor * (0.30 * (1.0 - thickness));
        cloud = mix(cloud, cloud * vec3(0.62, 0.69, 0.82), uSkyStorm * 0.45);
        vec2 sunward = normalize(uSkySun.xz + vec2(0.001));
        float edgeLight = clamp((valueNoise(p * 2.0) - valueNoise((p + sunward * 0.18) * 2.0)) * 3.0 + 0.5, 0.0, 1.0);
        float daylight = smoothstep(-0.12, 0.20, sunHeight);
        vec3 cloudDay = vec3(0.85, 0.88, 0.93) * (0.66 + edgeLight * 0.34) * (1.0 - 0.65 * uSkyPrecip) * (1.0 - 0.25 * uSkyStorm);
        cloud = mix(cloud, cloudDay, daylight * 0.65);
        vec3 rim = mix(vec3(0.85, 0.91, 1.0), vec3(1.0, 0.49, 0.24), twilight);
        cloud += rim * edgeLight * (0.12 + 0.30 * (1.0 - thickness)) * (1.0 - night) * (1.0 - uSkyPrecip * 0.85);
        // Warm sunlit edges, and blue-grey rain-bearing undersides.
        cloud += dusk * twilight * (0.12 + 0.30 * pow(facing, 3.0)) * (1.0 - uSkyPrecip * 0.6);
        cloud += uSunColor * pow(facing, 16.0) * (1.0 - thickness) * clear * 0.20;
        cloud += vec3(0.78, 0.85, 1.0) * uFlash * (0.7 + thickness);
        sky = mix(sky, cloud, coverage);
    }
    sky = mix(sky, uFogColor, uSkyMist * 0.88);
    // The lowest horizon meets the world's atmospheric fog without a seam.
    return max(mix(uFogColor, sky, smoothstep(-0.02, 0.025, dir.y)), vec3(0.0));
}
)glsl";

} // namespace ocim
