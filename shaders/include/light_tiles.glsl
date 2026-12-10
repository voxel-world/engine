const uint LIGHT_TILE_SIZE       = 16u;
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

uint lightTileIndex(ivec2 pixel) {
    return (uint(pixel.y) / LIGHT_TILE_SIZE) * push.extent.z + (uint(pixel.x) / LIGHT_TILE_SIZE);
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

layout(set = LIGHT_TILES_SET, binding = 1, std430) buffer LightTileMasks {
    uint words[];
} lightTileMasks;

layout(set = LIGHT_TILES_SET, binding = 2, std430) buffer LightCounters {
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
bool lightTileEmpty(uint tile) {
    uint words = lightTileWords();
    uint any   = 0u;
    for (uint word = 0u; word < words; ++word) {
        any |= lightTileMasks.words[(tile * words) + word];
    }
    return any == 0u;
}

#ifdef LIGHT_TILES_GROUP_LIGHTS
shared PointLight groupLights[LIGHT_TILE_MOST_WORDS * 32u];
shared uint groupLightCount;

void gatherTileLights(uint tile, uint slot, uint threads) {
    uint words = lightTileWords();
    for (uint bit = slot; bit < words * 32u; bit += threads) {
        uint word = bit >> 5u;
        uint mask = lightTileMasks.words[(tile * words) + word];
        uint own  = 1u << (bit & 31u);
        if ((mask & own) == 0u) {
            continue;
        }
        uint before = uint(bitCount(mask & (own - 1u)));
        for (uint earlier = 0u; earlier < word; ++earlier) {
            before += uint(bitCount(lightTileMasks.words[(tile * words) + earlier]));
        }
        groupLights[before] = pointLights.items[bit];
    }
    if (slot == 0u) {
        uint count = 0u;
        for (uint word = 0u; word < words; ++word) {
            count += uint(bitCount(lightTileMasks.words[(tile * words) + word]));
        }
        groupLightCount = count;
    }
    barrier();
}
#endif
#endif
