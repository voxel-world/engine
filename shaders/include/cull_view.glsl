layout(set = 0, binding = 0) uniform CullFrustumData {
    vec4 planes[6];
    vec4 eye;
    uint ring_count;
    float rings_per_doubling;
    uint hidden_region;
    vec4 rings;
    vec4 view_eye;
    vec4 view_forward;
    vec4 view_right;
    vec4 view_up;
    ivec4 occluder_levels[12];
    uint occluder_level_count;
    uint drawn_rings;
} frustum_data;

layout(set = 0, binding = 1, std430) readonly buffer OccluderDepths {
    float depths[];
} occluders;

const uint OCCLUSION_OFF   = 0u;
const uint OCCLUSION_CULL  = 1u;
const uint OCCLUSION_CHECK = 2u;

uint occlusion_mode() {
    return uint(frustum_data.view_eye.w);
}

bool behind_occluders(vec3 bmin, vec3 bmax) {
    const float never = 3.0e38;

    vec3 eye = frustum_data.view_eye.xyz;

    float nearest = never;
    vec2 low      = vec2(never);
    vec2 high     = vec2(-never);
    for (int corner = 0; corner < 8; ++corner) {
        vec3 at = mix(bmin, bmax, bvec3((corner & 1) != 0, (corner & 2) != 0, (corner & 4) != 0)) - eye;

        float depth = dot(at, frustum_data.view_forward.xyz);
        if (depth <= frustum_data.view_forward.w) {
            return false;
        }

        vec2 on = vec2(dot(at, frustum_data.view_right.xyz), dot(at, frustum_data.view_up.xyz)) / depth;
        low     = min(low, on);
        high    = max(high, on);
        nearest = min(nearest, depth);
    }

    ivec4 finest = frustum_data.occluder_levels[0];
    vec2 size    = vec2(finest.yz);

    vec2 from = clamp(vec2(0.5 + (0.5 * low.x), 0.5 - (0.5 * high.y)), vec2(0.0), vec2(1.0)) * size;
    vec2 to   = clamp(vec2(0.5 + (0.5 * high.x), 0.5 - (0.5 * low.y)), vec2(0.0), vec2(1.0)) * size;

    float span = max(to.x - from.x, to.y - from.y);
    int level  = clamp(
        int(ceil(log2(max(span, 1.0)))), 0, int(frustum_data.occluder_level_count) - 1
    );

    ivec4 held  = frustum_data.occluder_levels[level];
    ivec2 edge  = held.yz - 1;
    ivec2 first = min(ivec2(floor(from)) >> level, edge);
    ivec2 last  = min(ivec2(floor(to)) >> level, edge);

    float farthest = 0.0;
    for (int y = first.y; y <= last.y; ++y) {
        for (int x = first.x; x <= last.x; ++x) {
            farthest = max(farthest, occluders.depths[held.x + (y * held.y) + x]);
        }
    }

    return nearest > farthest;
}
