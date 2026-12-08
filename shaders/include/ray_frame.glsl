layout(set = 1, binding = 0) uniform sampler2D depthMap;
layout(set = 1, binding = 1) uniform sampler2D normalMap;
layout(set = 1, binding = 2) uniform sampler2D motionMap;
layout(set = 1, binding = 3) uniform sampler2D sunTraced;
layout(set = 1, binding = 4) uniform sampler2D aoTraced;
layout(set = 1, binding = 5) uniform sampler2D historyBefore;
layout(set = 1, binding = 6) uniform sampler2D depthBefore;
layout(set = 1, binding = 7) uniform sampler2D historyNow;
layout(set = 1, binding = 8) uniform sampler2D depthNow;
layout(set = 1, binding = 9) uniform sampler2D localTraced;
layout(set = 1, binding = 10) uniform sampler2D localBefore;
layout(set = 1, binding = 11) uniform sampler2D localNow;
layout(set = 1, binding = 12) uniform sampler2D localSamples;
layout(set = 1, binding = 13, rgba16f) uniform writeonly image2D sunTracedOut;
layout(set = 1, binding = 14, rg16f) uniform writeonly image2D aoTracedOut;
layout(set = 1, binding = 15, rgba16f) uniform writeonly image2D historyOut;
layout(set = 1, binding = 16, r16f) uniform writeonly image2D depthOut;
layout(set = 1, binding = 17, rgba8) uniform writeonly image2D denoisedOut;
layout(set = 1, binding = 18, rgba16f) uniform writeonly image2D localOut;
layout(set = 1, binding = 19, std430) buffer SettleTiles {
    uvec4 header;
    uint tiles[];
} settleTiles;

layout(push_constant) uniform RayPush {
    uvec4 extent;
    vec4 light;
    vec4 reach;
} push;

const uint RAYS_SUN     = 1u << 0u;
const uint RAYS_AO      = 1u << 1u;
const uint RAYS_RAW     = 1u << 2u;
const uint RAYS_FRESH   = 1u << 3u;
const uint RAYS_SPATIAL = 1u << 4u;
const uint RAYS_SUN_IDLE  = 1u << 5u;
const uint RAYS_SUN_FRESH = 1u << 6u;
const uint RAYS_LOCAL     = 1u << 7u;

const float RAY_SUN_KEPT      = -1.0;
const float RAY_SUN_SKIPPED   = -2.0;

uint rayFrame() {
    return push.extent.z;
}

uint rayFlagsSet() {
    return push.extent.w;
}

uint localEvery() {
    return 1u << ((push.extent.w >> 8u) & 3u);
}

uint sunTracedSide(int row, uint frame) {
    return (uint(row) + frame) & 1u;
}

ivec2 aoExtent() {
    return ivec2((push.extent.xy + 1u) >> 1u);
}

ivec2 aoPixelOf(ivec2 cell, uint frame) {
    const ivec2 ORDER[4] = ivec2[4](ivec2(0, 0), ivec2(1, 1), ivec2(1, 0), ivec2(0, 1));
    ivec2 pixel = (cell * 2) + ORDER[frame & 3u];
    return min(pixel, ivec2(push.extent.xy) - 1);
}

#include "local_samples.glsl"
#include "ray_surface.glsl"
