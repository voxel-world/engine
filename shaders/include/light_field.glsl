#ifndef LIGHT_FIELD_SET
#define LIGHT_FIELD_SET 6
#endif

#include "light_kernel.glsl"

layout(set = LIGHT_FIELD_SET, binding = 0) uniform usampler3D skyTable;
layout(set = LIGHT_FIELD_SET, binding = 1) uniform sampler3D skyAtlas;

const uint LIGHT_UNKNOWN    = 256u;
const uint LIGHT_FIRST_PAGE = 512u;
const int LIGHT_WINDOW      = 16;
const int LIGHT_TABLE_MASK  = 127;
const uint LIGHT_ATLAS_X    = 64u;
const uint LIGHT_ATLAS_Y    = 32u;
const float LIGHT_LEVELS    = 16.0;
const float LIGHT_OPEN      = 1.0;
const float LIGHT_FIELD_SNAP = 0.01;

ivec3 lightAtlasCorner(uint entry) {
    uint page = entry - LIGHT_FIRST_PAGE;
    return ivec3(page % LIGHT_ATLAS_X, (page / LIGHT_ATLAS_X) % LIGHT_ATLAS_Y,
                 page / (LIGHT_ATLAS_X * LIGHT_ATLAS_Y)) * 8;
}

float lightLevelOf(uint entry, ivec3 voxel) {
    if (entry < LIGHT_UNKNOWN) {
        return float(entry) / LIGHT_LEVELS;
    }
    if (entry < LIGHT_FIRST_PAGE) {
        return LIGHT_OPEN;
    }
    return texelFetch(skyAtlas, lightAtlasCorner(entry) + (voxel & 7), 0).r;
}

bool lightFieldInWindow(ivec3 voxel) {
    uvec3 rel = uvec3((voxel >> 6) - ubo.sky_window.xyz);
    return all(lessThan(rel, uvec3(LIGHT_WINDOW)));
}

uint lightEntryAt(ivec3 voxel) {
    return texelFetch(skyTable, (voxel >> 3) & LIGHT_TABLE_MASK, 0).r;
}

float lightLevelAt(ivec3 voxel) {
    return lightFieldInWindow(voxel) ? lightLevelOf(lightEntryAt(voxel), voxel) : LIGHT_OPEN;
}

float lightBlended(uint entry, ivec3 low, vec3 blend) {
    if (entry < LIGHT_FIRST_PAGE) {
        return lightLevelOf(entry, low);
    }
    vec3 texel = vec3(lightAtlasCorner(entry) + (low & 7)) + blend + 0.5;
    return textureLod(skyAtlas, texel / vec3(textureSize(skyAtlas, 0)), 0.0).r;
}

bool lightOnGridFace(vec3 face, vec3 normal, out int axis) {
    vec3 along = abs(normal);
    axis       = along.x > along.y ? (along.x > along.z ? 0 : 2) : (along.y > along.z ? 1 : 2);
    return along[axis] > 1.0 - LIGHT_FIELD_SNAP && abs(fract(face[axis]) - 0.5) < LIGHT_FIELD_SNAP;
}

const uint LIGHT_OPEN_ENTRY = 16u;

uint lightPageEntryAt(ivec3 voxel) {
    return lightFieldInWindow(voxel) ? lightEntryAt(voxel) : LIGHT_OPEN_ENTRY;
}

float lightFieldOnFace(vec3 face, int axis) {
    ivec3 front = ivec3(floor(face));
    ivec3 across  = faceAcrossOf(axis);
    ivec3 down    = faceDownOf(axis);
    vec3 inside   = faceSpaceOf(face - vec3(front) - 0.5, axis);
    ivec2 own     = ivec2(inside.x < 0.0 ? 2 : 1, inside.y < 0.0 ? 2 : 1);
    vec4 acrossBy = lightKernel(inside.x + float(own.x - 1));
    vec4 downBy   = lightKernel(inside.y + float(own.y - 1));

    ivec3 first = front - (across * own.x) - (down * own.y);
    ivec3 last  = first + ((across + down) * 3);
    uint pageLow;
    uint pageAcross;
    uint pageDown;
    uint pageBoth;
    if (lightFieldInWindow(first) && lightFieldInWindow(last)) {
        pageLow    = lightEntryAt(first);
        pageAcross = lightEntryAt(first + (across * 3));
        pageDown   = lightEntryAt(first + (down * 3));
        pageBoth   = lightEntryAt(last);
    } else {
        pageLow    = lightPageEntryAt(first);
        pageAcross = lightPageEntryAt(first + (across * 3));
        pageDown   = lightPageEntryAt(first + (down * 3));
        pageBoth   = lightPageEntryAt(last);
    }

    bool onePage = pageLow == pageAcross && pageLow == pageDown && pageLow == pageBoth;
    if (onePage && pageLow < LIGHT_FIRST_PAGE) {
        return lightLevelOf(pageLow, first);
    }

    uint open = 0xFFFFu;
#ifdef LIGHT_FIELD_AIR_ONLY
    bool oneChunk = all(equal(first >> 6, last >> 6));
    if (oneChunk) {
        if (lightFieldKnows(front)) {
            open = ~occupancyWindow(first, across, down, faceDepthOf(front, axis), axis) & 0xFFFFu;
        }
    } else {
        for (int tap = 0; tap < 16; ++tap) {
            ivec3 voxel = first + (across * (tap & 3)) + (down * (tap >> 2));
            bool solid  = lightFieldKnows(voxel) && lightFieldSolid(voxel);
            open &= solid ? ~(1u << uint(tap)) : 0xFFFFu;
        }
    }
    uint ownBit = 1u << uint(own.x + (own.y << 2));
    uint reach  = (open & ownBit) != 0u ? ownBit : open;
    for (int spread = 0; spread < 3; ++spread) {
        reach |= ((reach & 0x7777u) << 1u) | ((reach & 0xEEEEu) >> 1u) | (reach << 4u) | (reach >> 4u);
        reach &= open;
    }
#else
    uint reach = open;
#endif

    float level = 0.0;
    float mass  = 0.0;
    if (onePage) {
        ivec3 skyBase = lightAtlasCorner(pageLow);
        for (int tap = 0; tap < 16; ++tap) {
            if (((reach >> uint(tap)) & 1u) == 0u) {
                continue;
            }
            ivec3 inPage = (first + (across * (tap & 3)) + (down * (tap >> 2))) & 7;
            float weight = acrossBy[tap & 3] * downBy[tap >> 2];
            level += texelFetch(skyAtlas, skyBase + inPage, 0).r * weight;
            mass  += weight;
        }
        return mass > 1.0e-4 ? level / mass : lightLevelAt(front);
    }

    ivec3 firstPage = first >> 3;
    for (int tap = 0; tap < 16; ++tap) {
        if (((reach >> uint(tap)) & 1u) == 0u) {
            continue;
        }
        ivec3 voxel    = first + (across * (tap & 3)) + (down * (tap >> 2));
        ivec3 apart    = (voxel >> 3) - firstPage;
        bool farAcross = any(notEqual(apart * across, ivec3(0)));
        bool farDown   = any(notEqual(apart * down, ivec3(0)));
        uint entry     = farDown ? (farAcross ? pageBoth : pageDown) : (farAcross ? pageAcross : pageLow);
        float weight   = acrossBy[tap & 3] * downBy[tap >> 2];
        level += lightLevelOf(entry, voxel) * weight;
        mass  += weight;
    }
    return mass > 1.0e-4 ? level / mass : lightLevelAt(front);
}

float lightField(vec3 fromBase, vec3 normal) {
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
    uint entry    = inWindow ? lightEntryAt(low) : 0u;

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
        return lightBlended(entry, low, blend);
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

    float level = 0.0;
    float mass  = 0.0;
    for (int corner = 0; corner < 8; ++corner) {
        ivec3 step   = ivec3(corner & 1, (corner >> 1) & 1, corner >> 2);
        vec3 weights = mix(1.0 - blend, blend, vec3(step));
        float weight = weights.x * weights.y * weights.z;
        if (weight <= 0.0) {
            continue;
        }
        ivec3 voxel = low + step;
        float found = !inWindow  ? lightLevelAt(voxel)
                    : onePage    ? lightLevelOf(entry, voxel)
                                 : lightLevelOf(lightEntryAt(voxel), voxel);
#ifdef LIGHT_FIELD_AIR_ONLY
        weight = ((reach >> uint(corner)) & 1u) != 0u ? weight : 0.0;
#endif
        level += found * weight;
        mass   += weight;
    }

    if (mass <= 1.0e-4) {
        return lightLevelAt(ivec3(floor(face)));
    }
    return level / mass;
}
