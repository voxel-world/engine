struct BlobData {
    vec4 position_radius;
    vec4 params;
    vec4 cull_a;
    vec4 cull_b;
};

#include "light_field.glsl"

#define LIGHT_POOL_SET 3
#include "light_pool.glsl"

layout(set = 3, binding = 1, std430) readonly buffer Blobs {
    BlobData items[];
} blobs;

layout(set = 3, binding = 2, std430) readonly buffer BlobCounts {
    uint counts[];
} blobCounts;

layout(set = 3, binding = 3, std430) readonly buffer BlobIndices {
    uint indices[];
} blobIndices;

const float SUN_TERMINATOR = 0.2;

float sunTerminator(vec3 normal) {
    return smoothstep(0.0, SUN_TERMINATOR, dot(normalize(-ubo.directional_light.direction), normal));
}

vec3 calculateDirectionalLight(vec3 normal) {
    vec3 lightDir = normalize(-ubo.directional_light.direction);

    float wrap = ubo.directional_light.wrap;
    float diff = max((dot(lightDir, normal) + wrap) / (1.0 + wrap), 0.0);

    return diff * ubo.directional_light.color * ubo.directional_light.intensity;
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
