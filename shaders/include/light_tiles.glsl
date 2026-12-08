const uint LIGHT_TILE_SIZE       = 16u;
const uint LIGHT_TILE_MOST_WORDS = 8u;

const uint LIGHT_COUNTER_RAYS      = 0u;
const uint LIGHT_COUNTER_LIT_TILES = 1u;
const uint LIGHT_COUNTER_MOST      = 2u;
const uint LIGHT_COUNTER_TILES     = 3u;
const uint LIGHT_COUNTER_BUCKETS   = 4u;
const uint LIGHT_BUCKET_COUNT      = 8u;

struct PointLight {
    vec3 position;
    float range;
    vec3 radiance;
    uint skipModel;
};

layout(push_constant) uniform LightTilesPush {
    uvec4 extent;
    uvec4 lights;
    vec4 tune;
} push;

uint lightTileWords() {
    return push.extent.w;
}

uint lightTileIndex(ivec2 pixel) {
    return (uint(pixel.y) / LIGHT_TILE_SIZE) * push.extent.z + (uint(pixel.x) / LIGHT_TILE_SIZE);
}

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

float pointLightGeometry(PointLight light, vec3 point, vec3 normal) {
    vec3 apart   = light.position - point;
    float square = dot(apart, apart);
    float far    = sqrt(square);
    if (far >= light.range || far <= 0.0) {
        return 0.0;
    }
    float arriving = dot(normal, apart) / far;
    if (arriving <= 0.0) {
        return 0.0;
    }
    float fraction = far / light.range;
    float fade     = 1.0 - (fraction * fraction);
    return arriving * fade * fade / max(square, 1.0);
}
