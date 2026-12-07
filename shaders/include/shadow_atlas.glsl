const int SHADOW_CELL = 64;

const uint SHADOW_LAYER_WORLD   = 0u;
const uint SHADOW_LAYER_OBJECTS = 1u;

const uint SHADOW_TILE_WORLD   = 1u;
const uint SHADOW_TILE_OBJECTS = 2u;

const float SHADOW_TEXEL_ANGLE = 3.5449077;

struct ShadowTile {
    vec3 origin;
    float range;
    uint place;
    uint flags;
    uint spare0;
    uint spare1;
};

ivec3 shadowPlace(uint packed) {
    return ivec3(
        int(packed & 255u) * SHADOW_CELL, int((packed >> 8u) & 255u) * SHADOW_CELL,
        SHADOW_CELL << int((packed >> 16u) & 3u)
    );
}

vec2 shadowSigns(vec2 value) {
    return vec2(value.x >= 0.0 ? 1.0 : -1.0, value.y >= 0.0 ? 1.0 : -1.0);
}

vec2 octahedralEncode(vec3 direction) {
    vec2 folded = direction.xy / (abs(direction.x) + abs(direction.y) + abs(direction.z));
    if (direction.z >= 0.0) {
        return folded;
    }
    return (1.0 - abs(folded.yx)) * shadowSigns(folded);
}

vec3 octahedralDecode(vec2 point) {
    vec3 direction = vec3(point, 1.0 - abs(point.x) - abs(point.y));
    float fold     = max(-direction.z, 0.0);
    direction.x += direction.x >= 0.0 ? -fold : fold;
    direction.y += direction.y >= 0.0 ? -fold : fold;
    return normalize(direction);
}

ivec2 shadowWrapTexel(ivec2 texel, int side) {
    if (texel.x < 0) {
        texel = ivec2(-1 - texel.x, side - 1 - texel.y);
    } else if (texel.x >= side) {
        texel = ivec2((2 * side) - 1 - texel.x, side - 1 - texel.y);
    }
    if (texel.y < 0) {
        texel = ivec2(side - 1 - texel.x, -1 - texel.y);
    } else if (texel.y >= side) {
        texel = ivec2(side - 1 - texel.x, (2 * side) - 1 - texel.y);
    }
    return clamp(texel, ivec2(0), ivec2(side - 1));
}

#ifdef SHADOW_ATLAS_SET
layout(set = SHADOW_ATLAS_SET, binding = 0) uniform sampler2DArray shadowAtlas;

layout(set = SHADOW_ATLAS_SET, binding = 1, std430) readonly buffer ShadowTiles {
    ShadowTile items[];
} shadowTiles;

const int SHADOW_TAPS = 12;
const vec2 SHADOW_DISC[SHADOW_TAPS] = vec2[](
    vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696, 0.457), vec2(-0.203, 0.621),
    vec2(0.962, -0.195), vec2(0.473, -0.480), vec2(0.519, 0.767), vec2(0.185, -0.893),
    vec2(0.507, 0.064), vec2(0.896, 0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598)
);

float shadowDepth(ShadowTile tile, ivec3 place, vec2 at) {
    ivec2 texel = shadowWrapTexel(ivec2(floor(at)), place.z) + place.xy;
    float near  = texelFetch(shadowAtlas, ivec3(texel, int(SHADOW_LAYER_WORLD)), 0).r;
    if ((tile.flags & SHADOW_TILE_OBJECTS) != 0u) {
        near = min(near, texelFetch(shadowAtlas, ivec3(texel, int(SHADOW_LAYER_OBJECTS)), 0).r);
    }
    return near * tile.range;
}

float shadowVisibility(ShadowTile tile, vec3 receiver, vec3 normal, float lightRadius) {
    if ((tile.flags & SHADOW_TILE_WORLD) == 0u) {
        return 1.0;
    }

    ivec3 place = shadowPlace(tile.place);
    float side  = float(place.z);

    vec3 toward    = receiver - tile.origin;
    float distance = length(toward);
    if (distance >= tile.range || distance < 1.0e-3) {
        return 1.0;
    }

    float texelAngle = SHADOW_TEXEL_ANGLE / side;
    float footprint  = distance * texelAngle;
    vec3 lifted      = receiver + (normal * (0.1 + (0.5 * footprint)));
    toward           = lifted - tile.origin;
    distance         = length(toward);

    vec2 at     = ((octahedralEncode(toward / distance) * 0.5) + 0.5) * side;
    float limit = distance - (0.5 + footprint);

    float search  = clamp((lightRadius / max(distance, 1.0)) / texelAngle, 1.0, 6.0);
    float blocked = 0.0;
    float sum     = 0.0;
    for (int tap = 0; tap < SHADOW_TAPS; ++tap) {
        float near = shadowDepth(tile, place, at + (SHADOW_DISC[tap] * search));
        if (near < limit) {
            blocked += 1.0;
            sum += near;
        }
    }
    if (blocked == 0.0) {
        return 1.0;
    }

    float blocker  = max(sum / blocked, 0.5);
    float penumbra = lightRadius * (distance - blocker) / blocker;
    float radius   = clamp((penumbra / distance) / texelAngle, 0.75, 8.0);

    float lit = 0.0;
    for (int tap = 0; tap < SHADOW_TAPS; ++tap) {
        lit += shadowDepth(tile, place, at + (SHADOW_DISC[tap] * radius)) >= limit ? 1.0 : 0.0;
    }
    return lit / float(SHADOW_TAPS);
}
#endif
