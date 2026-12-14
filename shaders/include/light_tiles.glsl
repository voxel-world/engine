const uint LIGHT_TILE_MOST_WORDS = 8u;
const uint LIGHT_TILE_KEEP_MOST  = 32u;
const float LIGHT_TILE_SIMILAR   = 0.866;
const float LIGHT_TILE_REPEATED  = 0.02;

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

bool pointSummed() {
    return push.tune.z > 0.5;
}

float pointSumMost() {
    return push.tune.w;
}
#else
bool pointShapeField() {
    return false;
}

bool pointSummed() {
    return false;
}

float pointSumMost() {
    return 1.0;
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
const float POINT_LIGHT_HALF_VOXEL = 0.5;
const float POINT_TERMINATOR       = 0.2;
const float POINT_LIGHT_HALF_STEPS = 64.0;

vec3 pointLightInner(vec3 halfSize) {
    return max(halfSize - POINT_LIGHT_HALF_VOXEL, vec3(0.0));
}

float pointLightReachGain(vec3 halfSize) {
    return length(pointLightInner(halfSize));
}

float pointLightGeometry(PointLight light, vec3 point, vec3 normal) {
    vec3 apart = light.position - point;
    vec3 inner   = max(abs(apart) - pointLightInner(light.halfSize), vec3(0.0));
    float toward = dot(normal, apart);
    if (toward <= 0.0 || dot(inner, inner) >= light.range * light.range) {
        return 0.0;
    }
    float terminator = smoothstep(0.0, POINT_TERMINATOR, toward * inversesqrt(dot(apart, apart)));
    bool field   = pointShapeField();
    vec3 fromAir = field ? apart - (normal * POINT_FIELD_LIFT) : apart;
    vec3 gap     = max(abs(fromAir) - light.halfSize, vec3(0.0));
    float far2   = dot(gap, gap);
    float reach  = 0.0;
    float facing = 1.0;
    if (field) {
        vec3 soft = sqrt((gap * gap) + (POINT_FIELD_SOFT * POINT_FIELD_SOFT)) - POINT_FIELD_SOFT;
        reach     = soft.x + soft.y + soft.z;
    } else if (far2 > 0.0) {
        reach  = sqrt(far2);
        facing = mix(1.0, max(dot(normal, sign(fromAir) * gap) / reach, 0.0), POINT_FACING);
    }
    float level = max(light.range - reach, 0.0) / POINT_FULL_RANGE;
    return terminator * facing * level * level;
}

const vec3 POINT_LIGHT_LUMA = vec3(0.2126, 0.7152, 0.0722);

#if defined(LIGHT_TILES_SET) && !defined(LIGHT_TILES_OWN_PUSH)
#ifdef LIGHT_TILES_GROUP_LIGHTS
shared vec4 groupLights[LIGHT_TILE_MOST_WORDS * 32u];
shared uint groupLightIndex[LIGHT_TILE_MOST_WORDS * 32u];
shared uint groupLightCount;
shared uint groupMask[LIGHT_TILE_MOST_WORDS];
shared uint groupLow[3];
shared uint groupHigh[3];
shared uint groupSeen;
shared float groupScore[LIGHT_TILE_MOST_WORDS * 32u];
shared float groupLike[LIGHT_TILE_MOST_WORDS * 32u];
shared uint groupBest;
shared uint groupPicked[LIGHT_TILE_KEEP_MOST];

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
    return PointLight(place.xyz, place.w, tileLightHalfOf(groupLightIndex[slot]), 0u);
}

vec3 tileLightInView(PointLight light) {
    return mat3(ubo.view) * ((light.position / ubo.light_grid.w) - ubo.viewPos);
}

vec3 tileLightToward(PointLight light, vec3 middle) {
    vec3 apart = tileLightInView(light) - middle;
    return apart / max(length(apart), 1.0e-4);
}

void keepTileLights(uint slot, uint threads) {
    uint keep  = min(push.lights.y, LIGHT_TILE_KEEP_MOST);
    uint count = groupLightCount;
    if (keep == 0u || count <= keep) {
        return;
    }

    vec3 low    = vec3(floatOfOrdered(groupLow[0]), floatOfOrdered(groupLow[1]), floatOfOrdered(groupLow[2]));
    vec3 high   = vec3(floatOfOrdered(groupHigh[0]), floatOfOrdered(groupHigh[1]), floatOfOrdered(groupHigh[2]));
    vec3 middle = (low + high) * 0.5;
    float voxel = 1.0 / ubo.light_grid.w;
    for (uint index = slot; index < count; index += threads) {
        PointLight light  = groupLightAt(index);
        vec3 centre       = tileLightInView(light);
        vec3 outside      = max(low - centre, vec3(0.0)) + max(centre - high, vec3(0.0));
        float level       = max(light.range + pointLightReachGain(light.halfSize) - (length(outside) / voxel), 0.0);
        groupScore[index] = level * level;
        groupLike[index]  = -1.0;
    }
    barrier();

    for (uint pick = 0u; pick < keep; ++pick) {
        if (slot == 0u) {
            groupBest = 0u;
        }
        barrier();
        uint best = 0u;
        for (uint index = slot; index < count; index += threads) {
            float like = groupLike[index];
            if (like > 1.5) {
                continue;
            }
            float novelty = clamp((1.0 - like) / (1.0 - LIGHT_TILE_SIMILAR), LIGHT_TILE_REPEATED, 1.0);
            best          = max(best, (orderedOf(groupScore[index] * novelty) & 0xFFFFFF00u) | index);
        }
        if (best != 0u) {
            atomicMax(groupBest, best);
        }
        barrier();
        uint chosen  = groupBest & 0xFFu;
        vec3 towards = tileLightToward(groupLightAt(chosen), middle);
        if (slot == 0u) {
            groupPicked[pick] = chosen;
        }
        for (uint index = slot; index < count; index += threads) {
            groupLike[index] = index == chosen
                ? 2.0
                : max(groupLike[index], dot(tileLightToward(groupLightAt(index), middle), towards));
        }
        barrier();
    }

    vec4 held      = vec4(0.0);
    uint heldIndex = 0u;
    if (slot < keep) {
        held      = groupLights[groupPicked[slot]];
        heldIndex = groupLightIndex[groupPicked[slot]];
    }
    barrier();
    if (slot < keep) {
        groupLights[slot]     = held;
        groupLightIndex[slot] = heldIndex;
    }
    if (slot == 0u) {
        groupLightCount = keep;
    }
    barrier();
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
    keepTileLights(slot, threads);
}
#endif
#endif
