const uint LIGHT_SHADOW_FACES      = 6u;
const uint LIGHT_SHADOW_GROUP      = 8u;
const uint LIGHT_SHADOW_OPEN       = 0x7FFFFFFFu;
const uint LIGHT_SHADOW_MODEL      = 0x7FFFFFFEu;
const uint LIGHT_SHADOW_INSIDE     = 0x7FFFFFFDu;
const float LIGHT_SHADOW_REACH     = 1.0;
const uint LIGHT_SHADOW_LIGHTS     = 256u;
const int LIGHT_SHADOW_BLOCK_BIAS  = 256;
const float LIGHT_SHADOW_NEAR      = 1.0;

#ifdef LIGHT_SHADOW_WRITE
layout(std430, set = LIGHT_SHADOW_SET, binding = 0) writeonly buffer LightShadowTexels {
    uvec2 texels[];
} lightShadow;
#else
layout(std430, set = LIGHT_SHADOW_SET, binding = 0) readonly buffer LightShadowTexels {
    uvec2 texels[];
} lightShadow;
#endif

layout(std430, set = LIGHT_SHADOW_SET, binding = 1) readonly buffer LightShadowTable {
    uint slots[LIGHT_SHADOW_LIGHTS];
    uvec2 builds[LIGHT_SHADOW_LIGHTS];
} lightShadowTable;

uint lightShadowFace(int axis, bool positive) {
    return uint(axis * 2) + (positive ? 0u : 1u);
}

uint lightShadowIndex(uint light, uint side, uint face, uvec2 at) {
    return ((((light * LIGHT_SHADOW_FACES) + face) * side) + at.y) * side + at.x;
}

vec3 lightShadowDirection(uint face, vec2 across) {
    int major  = int(face >> 1u);
    vec3 along = vec3(0.0);
    along[major]           = (face & 1u) == 0u ? 1.0 : -1.0;
    along[(major + 1) % 3] = across.x;
    along[(major + 2) % 3] = across.y;
    return normalize(along);
}

uint lightShadowBlock(ivec3 low, int level) {
    uvec3 at = uvec3(low + LIGHT_SHADOW_BLOCK_BIAS);
    return at.x | (at.y << 9u) | (at.z << 18u) | (uint(level) << 27u);
}

#ifndef LIGHT_SHADOW_WRITE
const uint LIGHT_SHADOW_CLEAR  = 0u;
const uint LIGHT_SHADOW_HIT    = 1u;
const uint LIGHT_SHADOW_BESIDE = 2u;
const uint LIGHT_SHADOW_COARSE = 3u;

uint lightShadowBlocks(uint code, vec3 corner, vec3 start, vec3 inverse, float skip, int axis,
                       float plane, float outward) {
    ivec3 at  = ivec3(code & 511u, (code >> 9u) & 511u, (code >> 18u) & 511u) - LIGHT_SHADOW_BLOCK_BIAS;
    vec3 low  = corner + vec3(at);
    uint level = code >> 27u;
    if (level != 0u) {
        return LIGHT_SHADOW_COARSE;
    }
    vec3 high = low + 1.0;
    vec3 a    = (low - start) * inverse;
    vec3 b    = (high - start) * inverse;
    vec3 near = min(a, b);
    vec3 far  = max(a, b);
    float enter = max(max(near.x, near.y), max(near.z, skip));
    float leave = min(min(far.x, far.y), min(far.z, 1.0));
    if (enter < leave) {
        return LIGHT_SHADOW_HIT;
    }
    bool under = axis >= 0 && (outward > 0.0 ? high[axis] == plane : low[axis] == plane);
    return under ? LIGHT_SHADOW_BESIDE : LIGHT_SHADOW_CLEAR;
}

float lightShadowVisible(uint light, uint side, vec3 lamp, vec3 point, vec3 normal, vec3 origin,
                         float skip) {
    vec3 apart     = point - lamp;
    vec3 reach     = abs(apart);
    int major      = reach.x >= reach.y && reach.x >= reach.z ? 0 : (reach.y >= reach.z ? 1 : 2);
    if (reach[major] <= 0.0) {
        return 1.0;
    }

    uint slot      = lightShadowTable.slots[light];
    float texel    = 2.0 * reach[major] / float(side);
    float lifted   = length(apart + (normal * texel));
    vec3 start     = origin;
    vec3 toLamp    = lamp - start;
    float span     = max(length(toLamp), 1.0e-6);
    float skipped  = skip / span;
    vec3 inverse   = 1.0 / mix(toLamp, vec3(1.0e-12), lessThan(abs(toLamp), vec3(1.0e-12)));
    vec3 corner    = floor(lamp);
    vec3 facing    = abs(normal);
    int axis       = facing.x > 0.999 ? 0 : (facing.y > 0.999 ? 1 : (facing.z > 0.999 ? 2 : -1));
    float plane    = axis >= 0 ? round(point[axis]) : 0.0;
    axis           = axis >= 0 && abs(point[axis] - plane) < 0.04 ? axis : -1;
    float outward  = axis >= 0 ? normal[axis] : 0.0;
    uint face      = lightShadowFace(major, apart[major] > 0.0);
    vec2 across    = vec2(apart[(major + 1) % 3], apart[(major + 2) % 3]) / reach[major];
    vec2 at        = (((across * 0.5) + 0.5) * float(side)) - 0.5;
    ivec2 base     = ivec2(floor(at));
    vec2 blend     = at - vec2(base);

    float open     = 0.0;
    float spared   = 0.0;
    uint hidden    = 0u;
    for (int tap = 0; tap < 4; ++tap) {
        ivec2 offset = ivec2(tap & 1, tap >> 1);
        uvec2 cell   = uvec2(clamp(base + offset, ivec2(0), ivec2(int(side) - 1)));
        uvec2 stored = lightShadow.texels[lightShadowIndex(slot, side, face, cell)];
        vec2 pair    = mix(1.0 - blend, blend, vec2(offset));
        float weight = pair.x * pair.y;
        float found  = uintBitsToFloat(stored.y);
        if (stored.x == LIGHT_SHADOW_OPEN) {
            open += weight;
        } else if (stored.x == LIGHT_SHADOW_MODEL) {
            open += lifted - skip <= found ? weight : 0.0;
        } else if (stored.x == LIGHT_SHADOW_INSIDE) {
            ++hidden;
        } else {
            uint blocked = lightShadowBlocks(stored.x, corner, start, inverse, skipped, axis, plane,
                                              outward);
            if (blocked == LIGHT_SHADOW_HIT) {
                return 0.0;
            }
            if (blocked == LIGHT_SHADOW_COARSE) {
                float size = float(1u << (stored.x >> 27u));
                open      += lifted <= found + (size * 1.75) ? weight : 0.0;
            } else if (blocked == LIGHT_SHADOW_CLEAR && found < lifted - LIGHT_SHADOW_NEAR - skip) {
                spared += weight;
                ++hidden;
            } else {
                open += weight;
            }
        }
    }
    return hidden == 4u ? 0.0 : open + spared;
}
#endif
