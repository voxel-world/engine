struct LightSource {
    vec3 low;
    uint kind;
    vec3 high;
    float reach;
    vec3 centre;
    float power;
    vec3 radiance;
    uint voxels;
};

const uint LIGHT_KIND_CLUSTER = 0u;
const uint LIGHT_KIND_POINT   = 1u;

vec3 lightSourceCentre(LightSource source) {
    return (source.low + source.high) * 0.5;
}

float lightSourceCullRadius(LightSource source) {
    return source.reach + (length(source.high - source.low) * 0.5);
}

float lightSourceAt(LightSource source, vec3 point, vec3 normal) {
    vec3 apart   = lightSourceCentre(source) - point;
    float square = dot(apart, apart);
    float far    = sqrt(square);
    if (far >= source.reach || far <= 0.0) {
        return 0.0;
    }
    float arriving = dot(normal, apart) / far;
    if (arriving <= 0.0) {
        return 0.0;
    }
    float fraction = far / source.reach;
    float fade     = 1.0 - (fraction * fraction);
    return source.power * arriving * fade * fade / max(square, 1.0);
}

#ifdef LIGHT_POOL_SET
layout(set = LIGHT_POOL_SET, binding = 0, std430) readonly buffer LightSources {
    LightSource items[];
} lightSources;

uint clusterOf(vec2 pixel, float depth) {
    float raw   = (log(max(depth, 1e-6)) * ubo.clusters.z_scale) + ubo.clusters.z_bias;
    uint slices = uint(ubo.clusters.slices);
    uint slice  = uint(clamp(int(floor(raw)), 0, int(slices) - 1));

    uint tile_x = min(uint(pixel.x / ubo.clusters.tile_size), ubo.clusters.tiles_x - 1u);
    uint tile_y = min(uint(pixel.y / ubo.clusters.tile_size), ubo.clusters.tiles_y - 1u);

    return (((slice * ubo.clusters.tiles_y) + tile_y) * ubo.clusters.tiles_x) + tile_x;
}
#endif
