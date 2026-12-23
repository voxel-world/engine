layout(set = 1, binding = 0) uniform sampler2D depthMap;
layout(set = 1, binding = 1) uniform sampler2D normalMap;
layout(set = 1, binding = 2, rg16f) uniform writeonly image2D surfaceLightOut;

struct SurfaceCell {
    uint key;
    uint placeLow;
    uint placeHigh;
    uint light;
    uint reached;
    uint state;
    uint rest;
    uint lights[4];
    uint around[5];
    uint shown[3];
    uint seals[4];
    uint terrain[2];
    uint visits[4];
    uint beyond;
};

struct SurfaceEmitter {
    vec3 position;
    float range;
    vec3 halfSize;
    float power;
    uint kind;
    uint light;
    uint seal;
    uint body;
};

#ifdef SURFACE_LIGHT_CLAIMS
#define SURFACE_CELLS_ACCESS coherent
#else
#define SURFACE_CELLS_ACCESS readonly
#endif
layout(set = 1, binding = 3, std430) SURFACE_CELLS_ACCESS buffer SurfaceCells {
    SurfaceCell items[];
} surfaceCells;

layout(set = 1, binding = 4, std430) readonly buffer SurfaceEmitters {
    SurfaceEmitter items[];
} surfaceEmitters;

layout(set = 1, binding = 5, std430) buffer SurfaceCounters {
    uint live;
    uint rays;
    uint refused;
    uint spare;
} surfaceCounters;

layout(set = 1, binding = 6, std430) readonly buffer SurfaceLitTiles {
    ivec4 low;
    ivec4 across;
    uint words[];
} surfaceLitTiles;

layout(set = 1, binding = 7, std430) readonly buffer SurfaceNearLights {
    ivec4 low;
    ivec4 across;
    uint words[];
} surfaceNearLights;

layout(set = 1, binding = 8, std430) buffer SurfaceWork {
    uint groups;
    uint groupsY;
    uint groupsZ;
    uint count;
    uint slots[];
} surfaceWork;

layout(push_constant) uniform SurfaceLightPush {
    uvec4 extent;
    vec4 tune;
    uvec4 rays;
    vec4 changedLow;
    vec4 changedHigh;
} push;

#include "ray_surface.glsl"
#include "leaf_rest.glsl"
#include "light_kernel.glsl"

const uint SURFACE_SLOT_BITS   = 19u;
const uint SURFACE_SLOTS       = 1u << SURFACE_SLOT_BITS;
const uint SURFACE_PROBES      = 8u;
const uint SURFACE_NONE        = 0xFFFFFFFFu;
const uint SURFACE_FRAME_MASK  = 0xFFFFu;
const uint SURFACE_LOOSE       = 1u << 3u;
const uint SURFACE_LEAF        = 1u << 31u;
const uint SURFACE_KEPT_FRAMES = 90u;
const uint SURFACE_SETTLED     = 48u;
const uint SURFACE_REST        = 4u;
const uint SURFACE_WORK_GROUP  = 64u;
const uint SURFACE_LISTED      = 8u;
const uint SURFACE_NO_LIGHT    = 0xFFFFu;
const uint SURFACE_SURE_AFTER  = 16u;
const uint SURFACE_SHUT        = 0x80u;
const ivec3 SURFACE_PLACE_BIAS = ivec3(1 << 19, 1 << 15, 1 << 19);

struct SurfacePlace {
    ivec3 cell;
    uint side;
};

bool surfaceLitAt(vec3 voxel) {
    ivec3 at     = (ivec3(floor(voxel)) >> 3) - surfaceLitTiles.low.xyz;
    ivec3 across = surfaceLitTiles.across.xyz;
    if (any(lessThan(at, ivec3(0))) || any(greaterThanEqual(at, across))) {
        return true;
    }
    int row = ((at.z * across.y) + at.y) * (across.x >> 5);
    return ((surfaceLitTiles.words[row + (at.x >> 5)] >> uint(at.x & 31)) & 1u) != 0u;
}

struct SurfaceNear {
    uint first;
    uint count;
    bool everything;
};

SurfaceNear surfaceNearOf(ivec3 voxel) {
    ivec3 at     = (voxel >> 4) - surfaceNearLights.low.xyz;
    ivec3 across = surfaceNearLights.across.xyz;
    if (surfaceNearLights.low.w == 0 || any(lessThan(at, ivec3(0))) || any(greaterThanEqual(at, across))) {
        return SurfaceNear(0u, push.extent.w, true);
    }
    int tile   = (((at.z * across.y) + at.y) * across.x) + at.x;
    uint first = surfaceNearLights.words[tile];
    return SurfaceNear(uint(surfaceNearLights.across.w) + first, surfaceNearLights.words[tile + 1] - first, false);
}

uint surfaceNearAt(SurfaceNear near, uint at) {
    return near.everything ? at : surfaceNearLights.words[near.first + at];
}

vec3 surfaceNormalOf(uint side) {
    vec3 normal             = vec3(0.0);
    normal[(side & 7u) >> 1u] = (side & 1u) != 0u ? 1.0 : -1.0;
    return normal;
}

uvec2 surfacePacked(SurfacePlace place) {
    uvec3 at = uvec3(place.cell + SURFACE_PLACE_BIAS);
    return uvec2((at.x & 0xFFFFFu) | (place.side << 20u), (at.z & 0xFFFFFu) | 0x80000000u) |
           uvec2((at.y & 0xFFu) << 24u, ((at.y >> 8u) & 0xFFu) << 20u);
}

SurfacePlace surfaceUnpacked(uvec2 packed) {
    uint y = (packed.x >> 24u) | (((packed.y >> 20u) & 0xFFu) << 8u);
    return SurfacePlace(ivec3(packed.x & 0xFFFFFu, y, packed.y & 0xFFFFFu) - SURFACE_PLACE_BIAS,
                        (packed.x >> 20u) & 15u);
}

uint surfaceMixed(uint value) {
    value ^= value >> 16u;
    value *= 0x7FEB352Du;
    value ^= value >> 15u;
    value *= 0x846CA68Bu;
    return value ^ (value >> 16u);
}

uint surfaceHome(uvec2 packed) {
    return surfaceMixed(packed.x ^ surfaceMixed(packed.y ^ 0x9E3779B9u)) & (SURFACE_SLOTS - 1u);
}

uint surfaceKey(uvec2 packed) {
    return max(surfaceMixed(packed.y ^ surfaceMixed(packed.x ^ 0x51ED270Bu)), 1u);
}

uint surfaceFind(SurfacePlace place) {
    uvec2 packed = surfacePacked(place);
    uint home    = surfaceHome(packed);
    uint key     = surfaceKey(packed);
    for (uint probe = 0u; probe < SURFACE_PROBES; ++probe) {
        uint slot = (home + probe) & (SURFACE_SLOTS - 1u);
        if (surfaceCells.items[slot].key == key) {
            return slot;
        }
    }
    return SURFACE_NONE;
}

bool surfaceTurnNow(uint slot) {
    return ((slot + push.extent.z) % SURFACE_REST) == 0u;
}

uint surfaceTaken(uint state) {
    return (state >> 16u) & 0xFFu;
}

uint surfaceFrame() {
    return push.extent.z & SURFACE_FRAME_MASK;
}

float surfaceReached(uint packed) {
    return unpackHalf2x16(packed).x;
}

bool surfaceOnScreen(uint reached) {
    return ((surfaceFrame() - (reached >> 16u)) & SURFACE_FRAME_MASK) <= SURFACE_KEPT_FRAMES;
}

#ifdef SURFACE_LIGHT_CLAIMS
void surfaceClaim(SurfacePlace place, bool onScreen) {
    uint shown = (onScreen ? surfaceFrame() : surfaceFrame() + (SURFACE_FRAME_MASK >> 1u)) << 16u;
    uint found = surfaceFind(place);
    if (found == SURFACE_NONE) {
        uvec2 packed = surfacePacked(place);
        uint home    = surfaceHome(packed);
        uint key     = surfaceKey(packed);
        for (uint probe = 0u; probe < SURFACE_PROBES; ++probe) {
            uint slot = (home + probe) & (SURFACE_SLOTS - 1u);
            if (surfaceCells.items[slot].key != 0u) {
                continue;
            }
            uint before = atomicCompSwap(surfaceCells.items[slot].key, 0u, key);
            if (before == 0u) {
                surfaceCells.items[slot].light     = 0u;
                surfaceCells.items[slot].rest      = 0u;
                surfaceCells.items[slot].terrain[0] = 0u;
                surfaceCells.items[slot].terrain[1] = 0u;
                surfaceCells.items[slot].around[4] = 0u;
                for (int pair = 0; pair < 4; ++pair) {
                    surfaceCells.items[slot].lights[pair] = 0xFFFFFFFFu;
                    surfaceCells.items[slot].seals[pair]  = 0u;
                }
                surfaceCells.items[slot].reached   = shown;
                surfaceCells.items[slot].state     = surfaceFrame();
                surfaceCells.items[slot].placeLow  = packed.x;
                surfaceCells.items[slot].placeHigh = packed.y;
                return;
            }
            if (before == key) {
                return;
            }
        }
        atomicAdd(surfaceCounters.refused, 1u);
        return;
    }
    uint state = surfaceCells.items[found].state;
    if ((state & SURFACE_FRAME_MASK) != surfaceFrame()) {
        surfaceCells.items[found].state = (state & ~SURFACE_FRAME_MASK) | surfaceFrame();
    }
    uint reached = surfaceCells.items[found].reached;
    if (onScreen && (reached >> 16u) != surfaceFrame()) {
        surfaceCells.items[found].reached = (reached & 0xFFFFu) | shown;
    }
}

void surfaceClaimHost(SurfacePlace place, bool leaf) {
    surfaceClaim(place, true);
    uint found = surfaceFind(place);
    if (found == SURFACE_NONE) {
        return;
    }
    uint state = surfaceCells.items[found].state;
    uint host  = leaf ? SURFACE_LEAF : 0u;
    if ((state & SURFACE_LEAF) != host) {
        surfaceCells.items[found].state = (state & ~SURFACE_LEAF) | host;
    }
}
#endif

uint surfaceTerrainOf(uint slot, uint at) {
    return (surfaceCells.items[slot].terrain[at >> 2u] >> ((at & 3u) * 8u)) & 0xFFu;
}

uint surfaceSealOf(uint slot, uint at) {
    return (surfaceCells.items[slot].seals[at >> 1u] >> ((at & 1u) * 16u)) & 0xFFFFu;
}

uint surfaceVisitsOf(uint slot, uint at) {
    return (surfaceCells.items[slot].visits[at >> 1u] >> ((at & 1u) * 16u)) & 0xFFFFu;
}

bool surfaceSolid(ivec3 voxel) {
    return occupancyNear(voxel) && occupancySolid(voxel);
}

struct SurfacePatch {
    ivec3 centre;
    ivec3 across;
    ivec3 down;
    vec3 acrossBy;
    vec3 downBy;
    uint side;
};

RaySurface surfaceRested(RaySurface surface) {
    surface.voxels = leafRest(surface.voxels, surface.normal, surface.rayFlags);
    return surface;
}

SurfacePatch surfacePatchOf(RaySurface surface) {
    uint side    = faceSideOf(surface.normal);
    int axis     = int(side >> 1u);
    vec3 facing  = surfaceNormalOf(side);
    vec3 air     = surface.voxels + baseVoxels() + (facing * 0.5);
    ivec3 centre = ivec3(floor(air));
    vec3 inside  = faceSpaceOf(air - vec3(centre), axis);
    bool loose   = (surface.rayFlags & RAY_OFF_GRID) != 0u;
    return SurfacePatch(centre, faceAcrossOf(axis), faceDownOf(axis), tentShares(inside.x),
                        tentShares(inside.y), side | (loose ? SURFACE_LOOSE : 0u));
}

SurfacePlace surfaceTap(SurfacePatch patchAt, int tap) {
    ivec3 cell = patchAt.centre + (patchAt.across * ((tap % 3) - 1)) + (patchAt.down * ((tap / 3) - 1));
    return SurfacePlace(cell, patchAt.side);
}
