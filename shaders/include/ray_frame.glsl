layout(set = 1, binding = 0) uniform sampler2D depthMap;
layout(set = 1, binding = 1) uniform sampler2D normalMap;
layout(set = 1, binding = 2) uniform sampler2D motionMap;
layout(set = 1, binding = 3) uniform sampler2D sunTraced;
layout(set = 1, binding = 4) uniform sampler2D aoTraced;
layout(set = 1, binding = 5) uniform sampler2D historyBefore;
layout(set = 1, binding = 6) uniform sampler2D depthBefore;
layout(set = 1, binding = 7) uniform sampler2D historyNow;
layout(set = 1, binding = 8) uniform sampler2D depthNow;
layout(set = 1, binding = 9, rg16f) uniform writeonly image2D sunTracedOut;
layout(set = 1, binding = 10, rg16f) uniform writeonly image2D aoTracedOut;
layout(set = 1, binding = 11, rgba16f) uniform writeonly image2D historyOut;
layout(set = 1, binding = 12, r16f) uniform writeonly image2D depthOut;
layout(set = 1, binding = 13, rgba8) uniform writeonly image2D denoisedOut;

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

const float RAY_SKY_DISTANCE = 65504.0;
const float RAY_SUN_KEPT      = -1.0;

uint rayFrame() {
    return push.extent.z;
}

uint rayFlagsSet() {
    return push.extent.w;
}

ivec2 aoExtent() {
    return ivec2((push.extent.xy + 1u) >> 1u);
}

ivec2 aoPixelOf(ivec2 cell, uint frame) {
    const ivec2 ORDER[4] = ivec2[4](ivec2(0, 0), ivec2(1, 1), ivec2(1, 0), ivec2(0, 1));
    ivec2 pixel = (cell * 2) + ORDER[frame & 3u];
    return min(pixel, ivec2(push.extent.xy) - 1);
}

struct RaySurface {
    bool present;
    vec3 voxels;
    vec3 normal;
    float viewDepth;
    uint rayFlags;
};

RaySurface raySurfaceAt(ivec2 pixel) {
    float depth = texelFetch(depthMap, pixel, 0).r;
    if (depth <= 0.0) {
        return RaySurface(false, vec3(0.0), vec3(0.0, 1.0, 0.0), RAY_SKY_DISTANCE, 0u);
    }

    vec4 packed  = texelFetch(normalMap, pixel, 0);
    vec3 eyeTo   = eyeOffsetOf(pixel, depth, push.extent.xy);
    vec3 world   = ubo.viewPos + (mat3(ubo.inverse_view) * eyeTo);
    vec3 normal  = decodeNormal(packed.xy);
    uint flags   = uint(round(packed.w * GBUFFER_RAY_STEPS));
    return RaySurface(true, voxelsFromWorld(world), normal, -eyeTo.z, flags);
}

float markedDepth(RaySurface surface) {
    return (surface.rayFlags & RAY_OFF_GRID) != 0u ? -surface.viewDepth : surface.viewDepth;
}

bool sameKind(float marked, float other) {
    return other != 0.0 && ((marked < 0.0) == (other < 0.0));
}

bool historyHolds(float stored, float marked, float expects, float slack) {
    return sameKind(marked, stored) && abs(abs(stored) - expects) <= (slack * expects);
}

const float RAY_MOVING_PIXELS = 0.5;

bool surfaceMoves(ivec2 pixel, RaySurface surface) {
    vec4 world  = vec4((surface.voxels / ubo.light_grid.w) + ubo.light_grid.xyz, 1.0);
    vec4 now    = ubo.proj * ubo.view * world;
    vec4 before = ubo.previous_view_projection * world;
    if (before.w <= 0.0) {
        return true;
    }
    vec2 still  = ((now.xy / now.w) - (before.xy / before.w)) * 0.5;
    vec2 motion = texelFetch(motionMap, pixel, 0).xy;
    vec2 apart  = (motion - still) * vec2(push.extent.xy);
    return dot(apart, apart) > (RAY_MOVING_PIXELS * RAY_MOVING_PIXELS);
}

vec3 eyeAtDepth(ivec2 pixel, float viewDepth) {
    vec2 ndc = (((vec2(pixel) + 0.5) / vec2(push.extent.xy)) * 2.0 - 1.0) - ubo.jitter.xy;
    vec4 ray = ubo.inverse_projection * vec4(ndc, 0.0, 1.0);
    if (ubo.proj[3][3] > 0.5) {
        return vec3(ray.xy / ray.w, -viewDepth);
    }
    return vec3(ray.xy / -ray.z, -1.0) * viewDepth;
}

float voxelFootprint(float viewDepth) {
    float span = ubo.proj[3][3] > 0.5 ? 1.0 : viewDepth;
    return span * ubo.light_grid.w * 2.0 / (abs(ubo.proj[1][1]) * float(push.extent.y));
}
