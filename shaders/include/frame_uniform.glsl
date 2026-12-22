struct DirectionalLightData {
    vec3 direction;
    vec3 color;
    float intensity;

    float wrap;
};

struct FogData {
    vec3 color;
    float near_distance;
    float far_distance;
    uint enabled;
    float detail_near;
    float detail_far;
};

struct CornerShadingData {
    float ao_strength;
    float ao_curve;
    float convex_strength;
    float convex_curve;
};

struct ClusterData {
    float z_scale;
    float z_bias;
    float tile_size;
    float slices;

    uint tiles_x;
    uint tiles_y;
    uint enabled;
};

layout(set = 0, binding = 0) uniform UniformBufferObject {
    mat4 view;
    mat4 proj;
    vec3 viewPos;

    DirectionalLightData directional_light;
    vec4 ambient_sky;
    vec4 ambient_ground;
    CornerShadingData corner_shading;
    vec4 cave_ambient;

    vec4 sky_params;
    vec4 lamp_params;
    vec4 glow_params;
    vec4 tonemap_params;

    uint debug_view;
    FogData fog;
    float blob_strength;

    ClusterData clusters;
    uvec4 blob_dims;
    vec4 occupancy_eye;
    ivec4 occupancy_base;
    vec4 light_grid;
    ivec4 sky_window;
    uvec4 shading_skips;

    mat4 inverse_projection;
    mat4 inverse_view;
    mat4 previous_view_projection;
    vec4 jitter;
    vec4 wind;
} ubo;

const uint SKIPS_CORNERS      = 1u << 0u;
const uint SKIPS_SKY_LIGHT    = 1u << 1u;
const uint SKIPS_POINT_LIGHTS = 1u << 2u;
const uint SKIPS_BLOB_SHADOWS = 1u << 3u;

vec3 baseVoxels() {
    return vec3(ubo.occupancy_base.xyz * 64);
}

float detailFade(float viewDepth) {
    if (viewDepth <= ubo.fog.detail_near) {
        return 1.0;
    }
    if (viewDepth >= ubo.fog.detail_far) {
        return 0.0;
    }
    float left = (ubo.fog.detail_far - viewDepth) / (ubo.fog.detail_far - ubo.fog.detail_near);
    return left * left * (3.0 - (2.0 * left));
}
