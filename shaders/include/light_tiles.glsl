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
    vec3 radiance;
    uint skipModel;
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

bool pointShapeField() {
    return push.tune.y > 0.5;
}
#else
bool pointShapeField() {
    return false;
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
const float POINT_FACING     = 0.5;
const float POINT_FIELD_LIFT = 0.5;
const float POINT_FIELD_SOFT = 0.5;

float pointLightGeometry(PointLight light, vec3 point, vec3 normal) {
    vec3 apart = light.position - point;
    float far  = length(apart);
    if (far >= light.range || far <= 0.0) {
        return 0.0;
    }
    float arriving = dot(normal, apart) / far;
    if (arriving <= 0.0) {
        return 0.0;
    }
    float reach  = far;
    float facing = POINT_FACING;
    if (pointShapeField()) {
        vec3 fromAir = apart - (normal * POINT_FIELD_LIFT);
        vec3 soft    = sqrt((fromAir * fromAir) + (POINT_FIELD_SOFT * POINT_FIELD_SOFT)) - POINT_FIELD_SOFT;
        reach        = soft.x + soft.y + soft.z;
        facing       = 0.0;
    }
    float level = max(light.range - reach, 0.0) / POINT_FULL_RANGE;
    return mix(1.0, arriving, facing) * level * level;
}

const vec3 POINT_LIGHT_LUMA = vec3(0.2126, 0.7152, 0.0722);

#if defined(LIGHT_TILES_SET) && !defined(LIGHT_TILES_OWN_PUSH)
#ifdef LIGHT_TILES_GROUP_LIGHTS
shared PointLight groupLights[LIGHT_TILE_MOST_WORDS * 32u];
shared uint groupLightIndex[LIGHT_TILE_MOST_WORDS * 32u];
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
            float radius     = light.range * units;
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
        groupLights[before]     = pointLights.items[bit];
        groupLightIndex[before] = bit;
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
