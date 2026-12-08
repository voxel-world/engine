layout(set = 1, binding = 0) uniform sampler2D depthMap;
layout(set = 1, binding = 1) uniform sampler2D normalMap;
layout(set = 1, binding = 2) uniform sampler2D motionMap;
layout(set = 1, binding = 3) uniform sampler2D directRaw;
layout(set = 1, binding = 4) uniform sampler2D historyBefore;
layout(set = 1, binding = 5) uniform sampler2D depthBefore;
layout(set = 1, binding = 6) uniform sampler2D historyNow;
layout(set = 1, binding = 7) uniform sampler2D depthNow;
layout(set = 1, binding = 8, rgba16f) uniform writeonly image2D directRawOut;
layout(set = 1, binding = 9, rgba16f) uniform writeonly image2D historyOut;
layout(set = 1, binding = 10, r16f) uniform writeonly image2D depthOut;
layout(set = 1, binding = 11, rgba16f) uniform writeonly image2D directOut;

layout(set = 1, binding = 12, std430) readonly buffer ReservoirsBefore {
    Reservoir items[];
} reservoirsBefore;

layout(set = 1, binding = 13, std430) buffer ReservoirsTemporal {
    Reservoir items[];
} reservoirsTemporal;

layout(set = 1, binding = 14, std430) writeonly buffer ReservoirsOut {
    Reservoir items[];
} reservoirsOut;

struct DirectProbe {
    vec4 reference;
    vec4 traced;
};

layout(set = 1, binding = 15, std430) writeonly buffer DirectProbes {
    DirectProbe items[];
} directProbes;

layout(push_constant) uniform DirectPush {
    uvec4 extent;
    vec4 tune;
} push;

const uint DIRECT_FRESH   = 1u << 0u;
const uint DIRECT_RAW     = 1u << 1u;
const uint DIRECT_SPATIAL = 1u << 2u;
const int DIRECT_PROBE_STRIDE = 16;

uint directFrame() {
    return push.extent.z;
}

bool directFlagged(uint flag) {
    return (push.extent.w & flag) != 0u;
}

float directHistoryFrames() {
    return push.tune.x;
}

float directSpatialRadius() {
    return push.tune.y;
}

int directSpatialTaps() {
    return int(push.tune.z);
}

int directInitialDraws() {
    return int(push.tune.w);
}

ivec2 directCells() {
    return ivec2((push.extent.xy + 1u) >> 1u);
}

ivec2 directPixelOf(ivec2 cell, uint frame) {
    const ivec2 ORDER[4] = ivec2[4](ivec2(0, 0), ivec2(1, 1), ivec2(1, 0), ivec2(0, 1));
    ivec2 pixel = (cell * 2) + ORDER[frame & 3u];
    return min(pixel, ivec2(push.extent.xy) - 1);
}

uint directCellIndex(ivec2 cell) {
    return uint(cell.x) + (uint(cell.y) * uint(directCells().x));
}

#include "ray_surface.glsl"

vec3 directPointOf(RaySurface surface) {
    return lightCandidatePoint(surface.voxels + vec3(ubo.occupancy_base.xyz * 64), surface.normal);
}
