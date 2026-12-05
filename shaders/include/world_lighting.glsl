struct BlobData {
    vec4 position_radius;
    vec4 params;
    vec4 cull_a;
    vec4 cull_b;
};

layout(set = 6, binding = 0) uniform sampler3D lightCascades[3];
layout(set = 6, binding = 1) uniform sampler3D lightTints[3];

const int LIGHT_LAST_CASCADE  = 2;
const float LIGHT_CELL[3]     = float[3](1.0, 4.0, 8.0);
const float LIGHT_SPAN[3]     = float[3](256.0, 512.0, 1024.0);
const float LIGHT_EDGE[3]     = float[3](96.0, 192.0, 480.0);
const float LIGHT_EDGE_BLEND  = 0.8;

vec4 cascadeLight(int cascade, vec3 fromBase, vec3 normal) {
    vec3 at = ((fromBase + (normal * (0.5 * LIGHT_CELL[cascade]))) / LIGHT_SPAN[cascade]) +
              ubo.light_wrap[cascade].xyz;

    if (cascade == 0) {
        return textureLod(lightCascades[0], at, 0.0);
    }
    if (cascade == 1) {
        return textureLod(lightCascades[1], at, 0.0);
    }
    return textureLod(lightCascades[2], at, 0.0);
}

vec3 cascadeTint(int cascade, vec3 fromBase, vec3 normal) {
    vec3 at = ((fromBase + (normal * (0.5 * LIGHT_CELL[cascade]))) / LIGHT_SPAN[cascade]) +
              ubo.light_wrap[cascade].xyz;

    if (cascade == 0) {
        return textureLod(lightTints[0], at, 0.0).rgb;
    }
    if (cascade == 1) {
        return textureLod(lightTints[1], at, 0.0).rgb;
    }
    return textureLod(lightTints[2], at, 0.0).rgb;
}

const vec4 LIGHT_OPEN_SKY = vec4(0.0, 0.0, 0.0, 1.0);
const float TINT_KNOWN    = 0.02;

struct CachedLight {
    vec4 levels;
    vec3 tint;
};

CachedLight cachedLight(vec3 position, vec3 normal) {
    vec3 fromBase = (position - ubo.light_grid.xyz) * ubo.light_grid.w;
    vec3 fromEye  = abs(fromBase - ubo.occupancy_eye.xyz);
    float reach   = max(fromEye.x, max(fromEye.y, fromEye.z));

    int cascade = reach < LIGHT_EDGE[0] ? 0 : (reach < LIGHT_EDGE[1] ? 1 : 2);

    float edge  = LIGHT_EDGE[cascade];
    float outer = smoothstep(edge * LIGHT_EDGE_BLEND, edge, reach);

    bool blends = outer > 0.0;
    bool last   = cascade == LIGHT_LAST_CASCADE;

    vec4 levels = cascadeLight(cascade, fromBase, normal);
    if (blends) {
        levels = mix(levels, last ? LIGHT_OPEN_SKY : cascadeLight(cascade + 1, fromBase, normal), outer);
    }
    if (levels.g <= 0.0) {
        return CachedLight(levels, vec3(1.0));
    }

    vec3 tint = cascadeTint(cascade, fromBase, normal);
    if (blends) {
        tint = mix(tint, last ? vec3(0.0) : cascadeTint(cascade + 1, fromBase, normal), outer);
    }

    float brightest = max(tint.r, max(tint.g, tint.b));
    vec3 hue        = brightest < TINT_KNOWN ? vec3(1.0) : tint / brightest;
    return CachedLight(levels, mix(vec3(1.0), hue, ubo.lamp_params.y));
}

struct PointLightData {
    vec4 position;
    vec4 color;

    float intensity;
    float range;
};

layout(set = 3, binding = 0, std430) readonly buffer PointLights {
    PointLightData lights[];
} pointLights;

layout(set = 3, binding = 1, std430) readonly buffer ClusterCounts {
    uint counts[];
} clusterCounts;

layout(set = 3, binding = 2, std430) readonly buffer ClusterIndices {
    uint indices[];
} clusterIndices;

layout(set = 3, binding = 3, std430) readonly buffer Blobs {
    BlobData items[];
} blobs;

layout(set = 3, binding = 4, std430) readonly buffer BlobCounts {
    uint counts[];
} blobCounts;

layout(set = 3, binding = 5, std430) readonly buffer BlobIndices {
    uint indices[];
} blobIndices;

vec3 calculateDirectionalLight(vec3 normal) {
    float sunElevation = -ubo.directional_light.direction.y;

    float dayFactor = smoothstep(0.2, 0.4, sunElevation);
    float twilightFactor = smoothstep(0.0, 0.2, sunElevation) * (1.0 - dayFactor);

    vec3 lightDir = normalize(-ubo.directional_light.direction);

    float wrap = ubo.directional_light.wrap;
    float diff = max((dot(lightDir, normal) + wrap) / (1.0 + wrap), 0.0);

    vec3 sunColor = ubo.directional_light.color * ubo.directional_light.intensity;
    vec3 twilightColor = vec3(1.0, 0.5, 0.2) * ubo.directional_light.intensity * 0.3;

    return diff * (sunColor * dayFactor + twilightColor * twilightFactor);
}

uint clusterOf(vec2 pixel, float depth) {
    float raw   = (log(max(depth, 1e-6)) * ubo.clusters.z_scale) + ubo.clusters.z_bias;
    uint slices = uint(ubo.clusters.slices);
    uint slice  = uint(clamp(int(floor(raw)), 0, int(slices) - 1));

    uint tile_x = min(uint(pixel.x / ubo.clusters.tile_size), ubo.clusters.tiles_x - 1u);
    uint tile_y = min(uint(pixel.y / ubo.clusters.tile_size), ubo.clusters.tiles_y - 1u);

    return (((slice * ubo.clusters.tiles_y) + tile_y) * ubo.clusters.tiles_x) + tile_x;
}

vec3 clusterHeat(uint count, uint cap) {
    if (count == 0u) {
        return vec3(0.0);
    }
    if (count > cap) {
        return vec3(1.0);
    }

    float t = clamp(float(count) / float(max(cap, 1u)), 0.0, 1.0);

    vec3 cold = vec3(0.10, 0.20, 0.80);
    vec3 mid  = vec3(0.10, 0.80, 0.20);
    vec3 warm = vec3(0.90, 0.80, 0.10);
    vec3 hot  = vec3(0.90, 0.10, 0.10);

    if (t < 0.33) {
        return mix(cold, mid, t / 0.33);
    }
    if (t < 0.66) {
        return mix(mid, warm, (t - 0.33) / 0.33);
    }
    return mix(warm, hot, (t - 0.66) / 0.34);
}

vec3 calculatePointLight(uint lightIndex, vec3 position) {
    PointLightData light = pointLights.lights[lightIndex];

    vec3 offset = light.position.xyz - position;

    float reach = length(offset);

    float raw = light.intensity * max(1.0 - (reach / max(light.range, 0.001)), 0.0);
    if (raw <= 0.0) {
        return vec3(0.0);
    }

    return light.color.xyz * pow(raw, ubo.lamp_params.w);
}

vec3 pointLighting(vec3 position, vec2 pixel, float depth) {
    vec3 sum = vec3(0.0);
    if (ubo.clusters.enabled == 0u) {
        for (uint i = 0; i < ubo.point_lights_count; i++) {
            sum += calculatePointLight(i, position);
        }
        return sum;
    }

    uint cluster = clusterOf(pixel, depth);
    uint cap     = ubo.clusters.cap;
    uint count   = min(clusterCounts.counts[cluster], cap);

    for (uint i = 0; i < count; i++) {
        sum += calculatePointLight(clusterIndices.indices[(cluster * cap) + i], position);
    }
    return sum;
}

float blobShadow(vec3 position, vec3 normal, vec2 pixel, float depth) {
    if (normal.y < -0.5) {
        return 1.0;
    }

    bool clustered = ubo.clusters.enabled == 1u;
    uint cap       = max(ubo.blob_dims.x, 1u);
    uint cluster   = 0u;
    uint count     = ubo.blob_dims.y;

    if (clustered) {
        cluster = clusterOf(pixel, depth);
        count   = min(blobCounts.counts[cluster], cap);
    }

    if (count == 0u) {
        return 1.0;
    }

    float darkest = 0.0;

    for (uint n = 0u; n < count; ++n) {
        uint i = clustered ? blobIndices.indices[(cluster * cap) + n] : n;

        vec4 body = blobs.items[i].position_radius;
        vec4 p    = blobs.items[i].params;

        float fall   = max(p.x, 0.001);
        float height = max(p.z, 0.001);

        float rise   = max(body.y - position.y, 0.0);
        float shrink = 1.0 / (1.0 + (rise / fall));

        float d = length(position.xz - body.xz) / max(body.w * shrink, 0.001);

        vec3  toBody = vec3(body.x, body.y + (0.5 * height), body.z) - position;
        vec3  dir    = toBody * inversesqrt(max(dot(toBody, toBody), 0.0001));

        float above = max(dir.y, 0.0);
        float lean  = max(dot(normal, dir), 0.0);

        float reach = max(p.w, 0.001);
        float tail  = 1.0 - smoothstep(0.75, 1.0, rise / reach);

        float a = (1.0 - smoothstep(0.6, 1.0, d)) * shrink * shrink * above * lean * tail * p.y;

        darkest = max(darkest, a);
    }

    return 1.0 - clamp(darkest * ubo.blob_strength, 0.0, 1.0);
}

vec3 calculateHemisphereAmbient(vec3 normal) {
    return mix(ubo.ambient_ground.rgb, ubo.ambient_sky.rgb, normal.y * 0.5 + 0.5);
}
