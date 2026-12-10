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
const float LIGHT_LEVELS    = 16.0;
const vec2 LIGHT_OPEN       = vec2(1.0, 0.0);
const float LIGHT_FIELD_SNAP = 0.01;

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

float lightBlended(uint entry, float unknown, ivec3 low, vec3 blend, bool sky) {
    if (entry < LIGHT_UNKNOWN) {
        return float(entry) / LIGHT_LEVELS;
    }
    if (entry < LIGHT_FIRST_PAGE) {
        return unknown;
    }
    vec3 texel = vec3(lightAtlasCorner(entry) + (low & 7)) + blend + 0.5;
    return sky ? textureLod(skyAtlas, texel / vec3(textureSize(skyAtlas, 0)), 0.0).r
               : textureLod(blockAtlas, texel / vec3(textureSize(blockAtlas, 0)), 0.0).r;
}

vec3 lightSplineWeights(float offset) {
    float before = 0.5 - offset;
    float after  = 0.5 + offset;
    return vec3(0.5 * before * before, 0.75 - (offset * offset), 0.5 * after * after);
}

vec4 lightSplineTaps(vec3 weights) {
    float split = weights.y * 0.5;
    float low   = weights.x + split;
    float high  = split + weights.z;
    return vec4(-1.0 + (split / max(low, 1.0e-6)), weights.z / max(high, 1.0e-6), low, high);
}

float lightSplineSampled(uint entry, float unknown, vec3 centre, vec3 across, vec3 down, vec4 acrossTaps,
                         vec4 downTaps, bool sky) {
    if (entry < LIGHT_UNKNOWN) {
        return float(entry) / LIGHT_LEVELS;
    }
    if (entry < LIGHT_FIRST_PAGE) {
        return unknown;
    }
    vec3 texel = vec3(lightAtlasCorner(entry)) + centre;
    vec3 size  = vec3(sky ? textureSize(skyAtlas, 0) : textureSize(blockAtlas, 0));
    float sum  = 0.0;
    for (int tap = 0; tap < 4; ++tap) {
        int side      = tap & 1;
        int row       = tap >> 1;
        vec3 at       = texel + (across * acrossTaps[side]) + (down * downTaps[row]);
        float weight  = acrossTaps[2 + side] * downTaps[2 + row];
        float sampled = sky ? textureLod(skyAtlas, at / size, 0.0).r : textureLod(blockAtlas, at / size, 0.0).r;
        sum += sampled * weight;
    }
    return sum;
}

bool lightOnGridFace(vec3 face, vec3 normal, out int axis) {
    vec3 along = abs(normal);
    axis       = along.x > along.y ? (along.x > along.z ? 0 : 2) : (along.y > along.z ? 1 : 2);
    return along[axis] > 1.0 - LIGHT_FIELD_SNAP && abs(fract(face[axis]) - 0.5) < LIGHT_FIELD_SNAP;
}

vec2 lightFieldOnFace(vec3 face, int axis) {
    ivec3 front = ivec3(floor(face));
    ivec3 across = ivec3(0);
    ivec3 down   = ivec3(0);
    across[(axis + 1) % 3] = 1;
    down[(axis + 2) % 3]   = 1;
    vec3 inside   = face - vec3(front) - 0.5;
    vec3 acrossBy = lightSplineWeights(inside[(axis + 1) % 3]);
    vec3 downBy   = lightSplineWeights(inside[(axis + 2) % 3]);

    ivec3 first   = front - across - down;
    ivec3 last    = front + across + down;
    bool inWindow = lightFieldInWindow(first) && lightFieldInWindow(last);
    bool onePage  = all(equal(first >> 3, last >> 3));
    uvec2 entries = inWindow && onePage ? lightEntriesAt(front) : uvec2(0u);

    uint open = 0x1FFu;
#ifdef LIGHT_FIELD_AIR_ONLY
    bool oneChunk = all(equal(first >> 6, last >> 6));
    if (oneChunk) {
        if (lightFieldKnows(front)) {
            OccupancyBricks held = occupancyBricksAround(front, (axis + 1) % 3, (axis + 2) % 3);
            open                 = ~occupancyPatch(held, front[axis], axis) & 0x1FFu;
        }
    } else {
        for (int tap = 0; tap < 9; ++tap) {
            ivec3 voxel = front + (across * ((tap % 3) - 1)) + (down * ((tap / 3) - 1));
            bool solid  = lightFieldKnows(voxel) && lightFieldSolid(voxel);
            open &= solid ? ~(1u << uint(tap)) : 0x1FFu;
        }
    }
    uint reach = (open & 0x10u) != 0u ? 0x10u : open;
    for (int spread = 0; spread < 2; ++spread) {
        reach |= ((reach & 0xDBu) << 1u) | ((reach & 0x1B6u) >> 1u) | (reach << 3u) | (reach >> 3u);
        reach &= open;
    }
#else
    uint reach = open;
#endif

    if (inWindow && onePage && reach == 0x1FFu) {
        vec3 centre     = vec3(front & 7) + 0.5;
        vec4 acrossTaps = lightSplineTaps(acrossBy);
        vec4 downTaps   = lightSplineTaps(downBy);
        return vec2(
            lightSplineSampled(entries.x, LIGHT_OPEN.x, centre, vec3(across), vec3(down), acrossTaps, downTaps, true),
            lightSplineSampled(entries.y, LIGHT_OPEN.y, centre, vec3(across), vec3(down), acrossTaps, downTaps, false)
        );
    }

    vec2 levels = vec2(0.0);
    float mass  = 0.0;
    for (int tap = 0; tap < 9; ++tap) {
        if (((reach >> uint(tap)) & 1u) == 0u) {
            continue;
        }
        float weight = acrossBy[tap % 3] * downBy[tap / 3];
        ivec3 voxel  = front + (across * ((tap % 3) - 1)) + (down * ((tap / 3) - 1));
        vec2 found   = !inWindow ? lightLevelsAt(voxel)
                     : onePage   ? lightLevelsOf(entries, voxel)
                                 : lightLevelsOf(lightEntriesAt(voxel), voxel);
        levels += found * weight;
        mass   += weight;
    }
    return mass > 1.0e-4 ? levels / mass : lightLevelsAt(front);
}

vec2 lightField(vec3 fromBase, vec3 normal) {
    vec3 face  = fromBase + (normal * 0.5) + vec3(ubo.occupancy_base.xyz * 64);
    int axis   = 0;
    if (lightOnGridFace(face, normal, axis)) {
        return lightFieldOnFace(face, axis);
    }
    vec3 at    = face - 0.5;
    ivec3 low  = ivec3(floor(at));
    vec3 blend = at - vec3(low);
    vec3 whole = round(blend);
    blend      = mix(blend, whole, lessThan(abs(blend - whole), vec3(LIGHT_FIELD_SNAP)));

    ivec3 high    = low + ivec3(greaterThan(blend, vec3(0.0)));
    bool inWindow = lightFieldInWindow(low) && lightFieldInWindow(high);
    bool onePage  = all(equal(low >> 3, high >> 3));
    uvec2 entries = inWindow ? lightEntriesAt(low) : uvec2(0u);

#ifdef LIGHT_FIELD_AIR_ONLY
    ivec3 front   = ivec3(floor(face));
    bool oneChunk = all(equal(low >> 6, (low + 1) >> 6));
    bool knowsLow = lightFieldKnows(low);

    uint open     = 0u;
    uint weighted = 0u;
    for (int corner = 0; corner < 8; ++corner) {
        ivec3 step  = ivec3(corner & 1, (corner >> 1) & 1, corner >> 2);
        ivec3 voxel = low + step;
        bool solid  = (oneChunk ? knowsLow : lightFieldKnows(voxel)) && lightFieldSolid(voxel);
        open |= solid ? 0u : (1u << uint(corner));
        vec3 weights = mix(1.0 - blend, blend, vec3(step));
        weighted |= (weights.x * weights.y * weights.z) > 0.0 ? (1u << uint(corner)) : 0u;
    }
    bool allAir = (open & weighted) == weighted;
#else
    bool allAir = true;
#endif

    if (inWindow && onePage && allAir) {
        return vec2(lightBlended(entries.x, LIGHT_OPEN.x, low, blend, true),
                    lightBlended(entries.y, LIGHT_OPEN.y, low, blend, false));
    }

#ifdef LIGHT_FIELD_AIR_ONLY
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
