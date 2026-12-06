struct LightSource {
    vec3 low;
    uint shape;
    vec3 radiance;
    float reach;
};

const uint LIGHT_SHAPE_SIZE_BITS  = 6u;
const uint LIGHT_SHAPE_SIZE_MASK  = 63u;
const uint LIGHT_SHAPE_OPEN_SHIFT = 18u;
const uint LIGHT_SHAPE_KIND_SHIFT = 24u;
const uint LIGHT_KIND_BOX         = 0u;
const uint LIGHT_KIND_POINT       = 1u;

uint lightSourceKind(LightSource source) {
    return (source.shape >> LIGHT_SHAPE_KIND_SHIFT) & 3u;
}

uint lightSourceOpen(LightSource source) {
    return (source.shape >> LIGHT_SHAPE_OPEN_SHIFT) & 63u;
}

vec3 lightSourceSize(LightSource source) {
    uvec3 size = uvec3(source.shape, source.shape >> LIGHT_SHAPE_SIZE_BITS,
                       source.shape >> (2u * LIGHT_SHAPE_SIZE_BITS)) & LIGHT_SHAPE_SIZE_MASK;
    return vec3(size + 1u);
}

vec3 lightSourceCentre(LightSource source) {
    if (lightSourceKind(source) == LIGHT_KIND_POINT) {
        return source.low;
    }
    return source.low + (lightSourceSize(source) * 0.5);
}

float lightSourceCullRadius(LightSource source) {
    if (lightSourceKind(source) == LIGHT_KIND_POINT) {
        return source.reach;
    }
    return source.reach + length(lightSourceSize(source) * 0.5);
}

#ifdef LIGHT_POOL_SET
layout(set = LIGHT_POOL_SET, binding = 0, std430) readonly buffer LightSources {
    LightSource items[];
} lightSources;

layout(set = LIGHT_POOL_SET, binding = 1, std430) readonly buffer ClusterCounts {
    uint counts[];
} clusterCounts;

layout(set = LIGHT_POOL_SET, binding = 2, std430) readonly buffer ClusterIndices {
    uint indices[];
} clusterIndices;

uint clusterOf(vec2 pixel, float depth) {
    float raw   = (log(max(depth, 1e-6)) * ubo.clusters.z_scale) + ubo.clusters.z_bias;
    uint slices = uint(ubo.clusters.slices);
    uint slice  = uint(clamp(int(floor(raw)), 0, int(slices) - 1));

    uint tile_x = min(uint(pixel.x / ubo.clusters.tile_size), ubo.clusters.tiles_x - 1u);
    uint tile_y = min(uint(pixel.y / ubo.clusters.tile_size), ubo.clusters.tiles_y - 1u);

    return (((slice * ubo.clusters.tiles_y) + tile_y) * ubo.clusters.tiles_x) + tile_x;
}
#endif
