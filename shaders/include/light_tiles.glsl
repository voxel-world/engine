#include "light_kernel.glsl"

const uint LIGHT_TILE_MOST_WORDS = 8u;

const uint LIGHT_COUNTER_RAYS      = 0u;
const uint LIGHT_COUNTER_LIT_TILES = 1u;
const uint LIGHT_COUNTER_MOST      = 2u;
const uint LIGHT_COUNTER_TILES     = 3u;
const uint LIGHT_COUNTER_BUCKETS   = 4u;
const uint LIGHT_BUCKET_COUNT      = 8u;
const uint LIGHT_COUNTER_FIRST_STAT = LIGHT_COUNTER_BUCKETS + LIGHT_BUCKET_COUNT;
const uint LIGHT_COUNTER_STATS      = 8u;

struct PointLight {
    vec3 position;
    float range;
    vec3 halfSize;
    uint skipModel;
    float weight;
};

#ifndef LIGHT_TILES_OWN_PUSH
layout(push_constant) uniform LightTilesPush {
    uvec4 extent;
    uvec4 lights;
    vec4 tune;
    uvec4 shadow;
} push;

uint lightTileWords() {
    return push.extent.w;
}

#endif

uint lightBucketOf(uint count) {
    return count == 0u ? 0u : min(findMSB(count) + 1u, LIGHT_BUCKET_COUNT - 1u);
}

#ifdef LIGHT_TILES_SET
layout(set = LIGHT_TILES_SET, binding = 0, std430) readonly buffer PointLights {
    PointLight items[];
} pointLights;

layout(set = LIGHT_TILES_SET, binding = 1, std430) buffer LightCounters {
    uint values[];
} lightCounters;
#endif

const float POINT_FULL_RANGE = 16.0;
const float POINT_FIELD_LIFT = 0.5;
const float POINT_LIGHT_HALF_VOXEL = 0.5;
const float POINT_LIGHT_HALF_STEPS = 64.0;
const float POINT_TERMINATOR_DEPTH = 1.0;
const vec4 POINT_TAPS = vec4(1.0, 0.0, -1.0, -2.0);

vec3 pointLightInner(vec3 halfSize) {
    return max(halfSize - POINT_LIGHT_HALF_VOXEL, vec3(0.0));
}

float pointLightReachGain(vec3 halfSize) {
    return length(pointLightInner(halfSize)) + POINT_FIELD_LIFT;
}

vec3 pointFaceAxes(vec3 value, int axis) {
    return axis == 0 ? value.yzx : (axis == 1 ? value.zxy : value);
}

struct PointFieldAt {
    vec3 point;
    vec3 normal;
    vec3 air;
    vec3 cell;
    int axis;
    vec4 alongU;
    vec4 alongV;
};

struct PointPeak {
    vec4 first;
    vec4 second;
    vec4 third;
    vec4 fourth;
    float least;
};

PointFieldAt pointFieldAt(vec3 point, vec3 normal) {
    vec3 air   = point + (normal * POINT_FIELD_LIFT);
    vec3 size  = abs(normal);
    int axis   = size.x >= max(size.y, size.z) ? 0 : (size.y >= size.z ? 1 : 2);
    vec3 along = vec3(equal(ivec3(0, 1, 2), ivec3(axis)));
    vec3 cell  = floor(air - (0.5 * (1.0 - along))) + 0.5;
    vec3 shift = pointFaceAxes(air - cell, axis);
    return PointFieldAt(point, normal, air, cell, axis, lightKernel(shift.x), lightKernel(shift.y));
}

float pointPeakLevel(PointPeak peak, PointFieldAt at) {
    vec4 rows = vec4(dot(at.alongV, peak.first), dot(at.alongV, peak.second),
                     dot(at.alongV, peak.third), dot(at.alongV, peak.fourth));
    float level = dot(at.alongU, rows);
    return level * level;
}

float pointLightGeometryInto(PointLight light, PointFieldAt at, inout PointPeak peak) {
    vec3 inner   = pointLightInner(light.halfSize);
    vec3 near    = max(abs(light.position - at.air) - inner, vec3(0.0));
    float toward = dot(at.normal, light.position - at.point);
    if (toward <= 0.0 || dot(near, near) >= light.range * light.range) {
        return 0.0;
    }
    inner          = pointFaceAxes(inner, at.axis);
    vec3 fromAir   = pointFaceAxes(light.position - at.cell, at.axis);
    vec4 acrossU   = max(abs(fromAir.x + POINT_TAPS) - inner.x, vec4(0.0));
    vec4 acrossV   = max(abs(fromAir.y + POINT_TAPS) - inner.y, vec4(0.0));
    float apart    = max(abs(fromAir.z) - inner.z, 0.0);
    float strength = light.weight * smoothstep(0.0, POINT_TERMINATOR_DEPTH, toward);
    float nearest  = min(min(acrossU.x, acrossU.y), min(acrossU.z, acrossU.w)) +
                     min(min(acrossV.x, acrossV.y), min(acrossV.z, acrossV.w)) + apart;
    float scale    = sqrt(strength) / POINT_FULL_RANGE;
    if ((light.range - nearest) * scale > peak.least) {
        vec4 base   = vec4(light.range - apart) - acrossV;
        peak.first  = max(peak.first, (base - acrossU.x) * scale);
        peak.second = max(peak.second, (base - acrossU.y) * scale);
        peak.third  = max(peak.third, (base - acrossU.z) * scale);
        peak.fourth = max(peak.fourth, (base - acrossU.w) * scale);
        vec4 least  = min(min(peak.first, peak.second), min(peak.third, peak.fourth));
        peak.least  = min(min(least.x, least.y), min(least.z, least.w));
    }
    float reach    = dot(at.alongU, acrossU) + dot(at.alongV, acrossV) + apart;
    float level    = max(light.range - reach, 0.0) / POINT_FULL_RANGE;
    return strength * level * level;
}

float pointLightGeometry(PointLight light, PointFieldAt at) {
    PointPeak unused = PointPeak(vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0), 0.0);
    return pointLightGeometryInto(light, at, unused);
}

const vec3 POINT_LIGHT_LUMA = vec3(0.2126, 0.7152, 0.0722);

#if defined(LIGHT_TILES_SET) && !defined(LIGHT_TILES_OWN_PUSH)
#ifdef LIGHT_TILES_GROUP_LIGHTS
shared vec4 groupLights[LIGHT_TILE_MOST_WORDS * 32u];
shared uint groupLightIndex[LIGHT_TILE_MOST_WORDS * 32u];
shared float groupWeight[LIGHT_TILE_MOST_WORDS * 32u];
shared uint groupLightCount;
shared uint groupMask[LIGHT_TILE_MOST_WORDS];
shared uint groupLow[3];
shared uint groupHigh[3];
shared uint groupSeen;

uint orderedOf(float value) {
    uint bits = floatBitsToUint(value);
    return (bits & 0x80000000u) != 0u ? ~bits : (bits | 0x80000000u);
}

float floatOfOrdered(uint ordered) {
    uint bits = (ordered & 0x80000000u) != 0u ? (ordered & 0x7FFFFFFFu) : ~ordered;
    return uintBitsToFloat(bits);
}

void openTileBounds(uint slot) {
    if (slot == 0u) {
        for (int axis = 0; axis < 3; ++axis) {
            groupLow[axis]  = 0xFFFFFFFFu;
            groupHigh[axis] = 0u;
        }
        groupSeen = 0u;
    }
    if (slot < LIGHT_TILE_MOST_WORDS) {
        groupMask[slot] = 0u;
    }
}

void widenTileBounds(vec3 low, vec3 high) {
    for (int axis = 0; axis < 3; ++axis) {
        atomicMin(groupLow[axis], orderedOf(low[axis]));
        atomicMax(groupHigh[axis], orderedOf(high[axis]));
    }
    groupSeen = 1u;
}

uint tileLightPacked(uint index, vec3 halfSize) {
    uvec3 steps = uvec3(clamp(round(halfSize * POINT_LIGHT_HALF_STEPS), vec3(0.0), vec3(255.0)));
    return index | (steps.x << 8u) | (steps.y << 16u) | (steps.z << 24u);
}

uint tileLightIndexOf(uint packed) {
    return packed & 0xFFu;
}

vec3 tileLightHalfOf(uint packed) {
    return unpackUnorm4x8(packed).yzw * (255.0 / POINT_LIGHT_HALF_STEPS);
}

PointLight groupLightAt(uint slot) {
    vec4 place = groupLights[slot];
    return PointLight(place.xyz, place.w, tileLightHalfOf(groupLightIndex[slot]), 0u, groupWeight[slot]);
}

void gatherTileLights(uint slot, uint threads) {
    uint words = lightTileWords();
    if (groupSeen != 0u && -floatOfOrdered(groupHigh[2]) < ubo.fog.detail_far) {
        vec3 low    = vec3(floatOfOrdered(groupLow[0]), floatOfOrdered(groupLow[1]), floatOfOrdered(groupLow[2]));
        vec3 high   = vec3(floatOfOrdered(groupHigh[0]), floatOfOrdered(groupHigh[1]), floatOfOrdered(groupHigh[2]));
        mat3 toView = mat3(ubo.view);
        float units = 1.0 / ubo.light_grid.w;
        uint count  = min(push.lights.x, words * 32u);
        for (uint index = slot; index < count; index += threads) {
            PointLight light = pointLights.items[index];
            vec3 centre      = toView * ((light.position * units) - ubo.viewPos);
            float radius     = (light.range + pointLightReachGain(light.halfSize)) * units;
            vec3 outside     = max(low - centre, vec3(0.0)) + max(centre - high, vec3(0.0));
            if (dot(outside, outside) <= radius * radius) {
                atomicOr(groupMask[index >> 5u], 1u << (index & 31u));
            }
        }
    }
    barrier();

    for (uint bit = slot; bit < words * 32u; bit += threads) {
        uint word = bit >> 5u;
        uint mask = groupMask[word];
        uint own  = 1u << (bit & 31u);
        if ((mask & own) == 0u) {
            continue;
        }
        uint before = uint(bitCount(mask & (own - 1u)));
        for (uint earlier = 0u; earlier < word; ++earlier) {
            before += uint(bitCount(groupMask[earlier]));
        }
        PointLight light        = pointLights.items[bit];
        groupLights[before]     = vec4(light.position, light.range);
        groupLightIndex[before] = tileLightPacked(bit, light.halfSize);
        groupWeight[before]     = light.weight;
    }
    if (slot == 0u) {
        uint count = 0u;
        for (uint word = 0u; word < words; ++word) {
            count += uint(bitCount(groupMask[word]));
        }
        groupLightCount = count;
        atomicAdd(lightCounters.values[LIGHT_COUNTER_TILES], 1u);
        atomicAdd(lightCounters.values[LIGHT_COUNTER_BUCKETS + lightBucketOf(count)], 1u);
        atomicMax(lightCounters.values[LIGHT_COUNTER_MOST], count);
        if (count > 0u) {
            atomicAdd(lightCounters.values[LIGHT_COUNTER_LIT_TILES], 1u);
        }
    }
    barrier();
}
#endif
#endif
