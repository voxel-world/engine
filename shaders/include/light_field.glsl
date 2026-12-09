#ifndef LIGHT_FIELD_SET
#define LIGHT_FIELD_SET 6
#endif

layout(set = LIGHT_FIELD_SET, binding = 0) uniform usampler3D skyTable;
layout(set = LIGHT_FIELD_SET, binding = 1) uniform sampler3D skyAtlas;
layout(set = LIGHT_FIELD_SET, binding = 2) uniform usampler3D blockTable;
layout(set = LIGHT_FIELD_SET, binding = 3) uniform sampler3D blockAtlas;

const uint LIGHT_UNKNOWN    = 256u;
const uint LIGHT_FIRST_PAGE = 512u;
const int LIGHT_WINDOW      = 16;
const int LIGHT_TABLE_MASK  = 127;
const uint LIGHT_ATLAS_X    = 64u;
const uint LIGHT_ATLAS_Y    = 32u;
const float LIGHT_LEVELS    = 255.0;
const vec2 LIGHT_OPEN       = vec2(1.0, 0.0);
const float LIGHT_FIELD_SNAP = 0.01;
const float LIGHT_AIR_SEEN   = 1.0e-3;
const float LIGHT_AIR_WHOLE  = 0.999;

ivec3 lightAtlasCorner(uint entry) {
    uint page = entry - LIGHT_FIRST_PAGE;
    return ivec3(page % LIGHT_ATLAS_X, (page / LIGHT_ATLAS_X) % LIGHT_ATLAS_Y,
                 page / (LIGHT_ATLAS_X * LIGHT_ATLAS_Y)) * 8;
}

float lightChannelAt(uint entry, float unknown, ivec3 inPage, bool sky) {
    if (entry < LIGHT_UNKNOWN) {
        return float(entry) / LIGHT_LEVELS;
    }
    if (entry < LIGHT_FIRST_PAGE) {
        return unknown;
    }
    ivec3 at = lightAtlasCorner(entry) + inPage;
    return sky ? texelFetch(skyAtlas, at, 0).r : texelFetch(blockAtlas, at, 0).r;
}

bool lightFieldInWindow(ivec3 voxel) {
    ivec3 rel = (voxel >> 6) - ubo.sky_window.xyz;
    return all(greaterThanEqual(rel, ivec3(0))) && all(lessThan(rel, ivec3(LIGHT_WINDOW)));
}

uvec2 lightEntriesAt(ivec3 voxel) {
    ivec3 cell = (voxel >> 3) & LIGHT_TABLE_MASK;
    return uvec2(texelFetch(skyTable, cell, 0).r, texelFetch(blockTable, cell, 0).r);
}

vec2 lightLevelsOf(uvec2 entries, ivec3 voxel) {
    ivec3 inPage = voxel & 7;
    return vec2(lightChannelAt(entries.x, LIGHT_OPEN.x, inPage, true),
                lightChannelAt(entries.y, LIGHT_OPEN.y, inPage, false));
}

vec2 lightLevelsAt(ivec3 voxel) {
    return lightFieldInWindow(voxel) ? lightLevelsOf(lightEntriesAt(voxel), voxel) : LIGHT_OPEN;
}

vec2 lightBlended(uint entry, float unknown, ivec3 low, vec3 blend, bool sky) {
    if (entry < LIGHT_UNKNOWN) {
        return vec2(float(entry) / LIGHT_LEVELS, 1.0);
    }
    if (entry < LIGHT_FIRST_PAGE) {
        return vec2(unknown, 1.0);
    }
    vec3 texel = vec3(lightAtlasCorner(entry) + (low & 7)) + blend + 0.5;
    vec2 mixed = sky ? textureLod(skyAtlas, texel / vec3(textureSize(skyAtlas, 0)), 0.0).rg
                     : textureLod(blockAtlas, texel / vec3(textureSize(blockAtlas, 0)), 0.0).rg;
    return mixed.y > LIGHT_AIR_SEEN ? vec2(mixed.x / mixed.y, mixed.y) : vec2(0.0);
}

vec2 lightField(vec3 fromBase, vec3 normal) {
    vec3 face  = fromBase + (normal * 0.5) + vec3(ubo.occupancy_base.xyz * 64);
    vec3 at    = face - 0.5;
    ivec3 low  = ivec3(floor(at));
    vec3 blend = at - vec3(low);
    vec3 whole = round(blend);
    blend      = mix(blend, whole, lessThan(abs(blend - whole), vec3(LIGHT_FIELD_SNAP)));

    ivec3 high    = low + ivec3(greaterThan(blend, vec3(0.0)));
    bool inWindow = lightFieldInWindow(low) && lightFieldInWindow(high);
    bool onePage  = all(equal(low >> 3, high >> 3));
    uvec2 entries = inWindow ? lightEntriesAt(low) : uvec2(0u);

    if (inWindow && onePage) {
        vec2 sky   = lightBlended(entries.x, LIGHT_OPEN.x, low, blend, true);
        vec2 block = lightBlended(entries.y, LIGHT_OPEN.y, low, blend, false);
#ifdef LIGHT_FIELD_AIR_ONLY
        bool blended = min(sky.y, block.y) >= LIGHT_AIR_WHOLE;
#else
        bool blended = sky.y > 0.0 && block.y > 0.0;
#endif
        if (blended) {
            return vec2(sky.x, block.x);
        }
    }

#ifdef LIGHT_FIELD_AIR_ONLY
    ivec3 front   = ivec3(floor(face));
    bool oneChunk = all(equal(low >> 6, (low + 1) >> 6));
    bool knowsLow = lightFieldKnows(low);

    uint open = 0u;
    for (int corner = 0; corner < 8; ++corner) {
        ivec3 voxel = low + ivec3(corner & 1, (corner >> 1) & 1, corner >> 2);
        bool solid  = (oneChunk ? knowsLow : lightFieldKnows(voxel)) && lightFieldSolid(voxel);
        open |= solid ? 0u : (1u << uint(corner));
    }
    ivec3 own    = clamp(front - low, ivec3(0), ivec3(1));
    uint ownBit  = 1u << uint(own.x | (own.y << 1) | (own.z << 2));
    uint reach   = (open & ownBit) != 0u ? ownBit : open;
    for (int spread = 0; spread < 3; ++spread) {
        reach |= ((reach & 0x55u) << 1u) | ((reach & 0xAAu) >> 1u) | ((reach & 0x33u) << 2u) |
                 ((reach & 0xCCu) >> 2u) | ((reach & 0x0Fu) << 4u) | ((reach & 0xF0u) >> 4u);
        reach &= open;
    }
#endif

    vec2 levels = vec2(0.0);
    float mass  = 0.0;
    for (int corner = 0; corner < 8; ++corner) {
        ivec3 step   = ivec3(corner & 1, (corner >> 1) & 1, corner >> 2);
        vec3 weights = mix(1.0 - blend, blend, vec3(step));
        float weight = weights.x * weights.y * weights.z;
        if (weight <= 0.0) {
            continue;
        }
        ivec3 voxel = low + step;
        vec2 found  = !inWindow  ? lightLevelsAt(voxel)
                    : onePage    ? lightLevelsOf(entries, voxel)
                                 : lightLevelsOf(lightEntriesAt(voxel), voxel);
#ifdef LIGHT_FIELD_AIR_ONLY
        weight = ((reach >> uint(corner)) & 1u) != 0u ? weight : 0.0;
#endif
        levels += found * weight;
        mass   += weight;
    }

    if (mass <= 1.0e-4) {
        return lightLevelsAt(ivec3(floor(face)));
    }
    return levels / mass;
}
