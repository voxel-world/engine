struct SunMapVersion {
    vec4 toward;
    vec4 across;
    vec4 up;
    ivec4 anchor;
    vec4 cascades[4];
};

layout(set = SUN_MAP_SET, binding = 0) uniform SunMapParams {
    SunMapVersion viewed[2];
    SunMapVersion building;
    SunMapVersion models;
    vec4 blur;
} sunMap;

#ifdef SUN_MAP_WRITES
layout(set = SUN_MAP_SET, binding = 1, r32f) uniform writeonly image2DArray sunMapOut;
#endif

layout(set = SUN_MAP_SET, binding = 2) uniform sampler2DArray sunMapLayers;

const float SUN_MAP_EMPTY   = -1.0e30;
const float SUN_MAP_GRAZE   = 0.15;
const int SUN_MAP_CASCADES  = 4;
const float SUN_MAP_BLEND   = 0.15;
const float SUN_MAP_MARGIN  = 4.0;
const float SUN_MAP_OFFSET  = 1.5;
const float SUN_MAP_EDGE    = 1.5;
const float SUN_MAP_SKEW    = 0.05;

struct SunFace {
    bool walled;
    int u;
    int v;
    ivec3 host;
    uint walls;
};

const uint SUN_WALL_PLUS_U  = 1u;
const uint SUN_WALL_MINUS_U = 2u;
const uint SUN_WALL_PLUS_V  = 4u;
const uint SUN_WALL_MINUS_V = 8u;

struct SunLines {
    vec4 plusU;
    vec4 minusU;
    vec4 plusV;
    vec4 minusV;
};
const float SUN_MAP_SPOT    = 0.7071068;
const vec2 SUN_MAP_SPOTS[4] = vec2[4](
    vec2(SUN_MAP_SPOT, SUN_MAP_SPOT), vec2(-SUN_MAP_SPOT, SUN_MAP_SPOT),
    vec2(-SUN_MAP_SPOT, -SUN_MAP_SPOT), vec2(SUN_MAP_SPOT, -SUN_MAP_SPOT)
);

vec3 sunMapShift(SunMapVersion version) {
    return vec3((ubo.occupancy_base.xyz << 6) - version.anchor.xyz);
}

struct SunPlane {
    float along;
    float perU;
    float perV;
    float slack;
};

SunPlane sunPlaneOf(SunMapVersion version, vec3 at, vec3 normal, float slack) {
    float facing = dot(normal, version.toward.xyz);
    if (facing < SUN_MAP_GRAZE) {
        return SunPlane(dot(at, version.toward.xyz), 0.0, 0.0, slack);
    }
    return SunPlane(
        dot(normal, at) / facing, -dot(normal, version.across.xyz) / facing,
        -dot(normal, version.up.xyz) / facing, slack
    );
}

struct SunTaps {
    float lit;
    float shut;
    float apart;
};

SunTaps sunGather(float layer, vec4 grid, SunPlane plane, vec2 at) {
    vec2 low    = floor(at - 0.5);
    vec2 blend  = at - 0.5 - low;
    vec4 stored = textureGather(sunMapLayers, vec3((low + 1.0) / grid.w, layer), 0);

    vec2 centre  = grid.xy + ((low + 0.5) * grid.z);
    float corner = plane.along + (plane.perU * centre.x) + (plane.perV * centre.y);
    float stepU  = plane.perU * grid.z;
    float stepV  = plane.perV * grid.z;
    vec4 surface = vec4(corner + stepV, corner + stepU + stepV, corner + stepU, corner);

    vec4 apart = stored - surface;
    vec4 shut  = vec4(greaterThan(apart, vec4(plane.slack)));
    vec4 open  = 1.0 - shut;
    float lit  = mix(mix(open.w, open.z, blend.x), mix(open.x, open.y, blend.x), blend.y);
    return SunTaps(lit, dot(shut, vec4(1.0)), dot(shut, apart));
}

vec3 sunMapLifted(SunMapVersion version, vec3 at, vec3 normal, float texel) {
    float facing = dot(normal, version.toward.xyz);
    return facing < SUN_MAP_GRAZE ? at + (normal * (SUN_MAP_OFFSET * texel)) : at;
}

vec2 sunMapAcross(SunMapVersion version, vec3 at) {
    return vec2(dot(at, version.across.xyz), dot(at, version.up.xyz));
}

#ifndef SUN_MAP_WRITES

vec4 sunLineOf(SunMapVersion version, vec4 grid, vec3 lifted, SunFace face, int axis, int other, float side, uint bit) {
    if (!face.walled || (face.walls & bit) == 0u || side * version.toward[axis] >= 0.0) {
        return vec4(0.0);
    }
    vec3 on  = lifted;
    on[axis] = float(face.host[axis] + (side > 0.0 ? 1 : 0) - version.anchor[axis]);

    vec2 along  = vec2(version.across[other], version.up[other]);
    vec2 inward = -side * vec2(version.across[axis], version.up[axis]);
    float span  = length(along);
    vec2 away   = vec2(-along.y, along.x) / max(span, SUN_MAP_SKEW);
    float faces = dot(away, inward);
    if (span < SUN_MAP_SKEW || abs(faces) < SUN_MAP_SKEW) {
        return vec4(0.0);
    }
    return vec4((sunMapAcross(version, on) - grid.xy) / grid.z, sign(faces) * away);
}

SunLines sunLinesOf(SunMapVersion version, vec4 grid, vec3 lifted, SunFace face) {
    return SunLines(
        sunLineOf(version, grid, lifted, face, face.u, face.v, 1.0, SUN_WALL_PLUS_U),
        sunLineOf(version, grid, lifted, face, face.u, face.v, -1.0, SUN_WALL_MINUS_U),
        sunLineOf(version, grid, lifted, face, face.v, face.u, 1.0, SUN_WALL_PLUS_V),
        sunLineOf(version, grid, lifted, face, face.v, face.u, -1.0, SUN_WALL_MINUS_V)
    );
}

vec2 sunKeptBy(vec4 line, vec2 at) {
    return at + (line.zw * max(SUN_MAP_EDGE - dot(at - line.xy, line.zw), 0.0));
}

vec2 sunKept(SunLines lines, vec2 at) {
    at = sunKeptBy(lines.plusU, at);
    at = sunKeptBy(lines.minusU, at);
    at = sunKeptBy(lines.plusV, at);
    return sunKeptBy(lines.minusV, at);
}

struct SunSearch {
    float shut;
    float apart;
    float centre;
};

SunSearch sunSearched(float layer, vec4 grid, SunPlane plane, vec2 at, mat2 spin, SunLines lines) {
    float search   = sunMap.blur.y / grid.z;
    SunTaps centre = sunGather(layer, grid, plane, sunKept(lines, at));
    SunSearch found = SunSearch(centre.shut, centre.apart, centre.lit);
    for (int spot = 0; spot < 4; ++spot) {
        SunTaps taps = sunGather(layer, grid, plane, sunKept(lines, at + (spin * SUN_MAP_SPOTS[spot]) * search));
        found.shut  += taps.shut;
        found.apart += taps.apart;
    }
    return found;
}

float sunBlurred(float layer, vec4 grid, SunPlane plane, vec2 at, mat2 spin, SunLines lines, SunSearch found) {
    if (found.shut <= 0.0) {
        return 1.0;
    }
    if (found.shut >= 20.0) {
        return 0.0;
    }
    float radius = max(((found.apart / found.shut) * sunMap.blur.x * 0.5) / grid.z, sunMap.blur.z);
    float lit    = found.centre;
    for (int spot = 0; spot < 4; ++spot) {
        lit += sunGather(layer, grid, plane, sunKept(lines, at + (spin * SUN_MAP_SPOTS[spot]) * radius)).lit;
    }
    return lit * 0.2;
}

mat2 sunSpin(vec2 turn) {
    return mat2(turn.x, turn.y, -turn.y, turn.x);
}

SunLines sunNoLines() {
    return SunLines(vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
}

bool sunMapCovers(vec2 at, float margin, vec4 within) {
    return all(greaterThanEqual(at, within.xy + margin)) && all(lessThanEqual(at, within.zw - margin));
}

float sunCascadeRoom(vec4 grid, vec2 across) {
    vec2 at     = (across - grid.xy) / grid.z;
    vec2 room   = min(at, vec2(grid.w) - at);
    float least = (sunMap.blur.y / grid.z) + SUN_MAP_MARGIN + SUN_MAP_OFFSET;
    return min(room.x, room.y) - least;
}

float sunCascadeVisibility(SunMapVersion version, vec3 at, int cascade, vec3 normal, float slack, vec2 turn,
                           SunFace face) {
    vec4 grid      = version.cascades[cascade];
    vec3 lifted    = sunMapLifted(version, at, normal, grid.z);
    vec2 texel     = (sunMapAcross(version, lifted) - grid.xy) / grid.z;
    SunPlane plane = sunPlaneOf(version, lifted, normal, slack);
    float layer    = float(version.anchor.w + cascade);
    mat2 spin      = sunSpin(turn);
    if (!face.walled) {
        SunSearch found = sunSearched(layer, grid, plane, texel, spin, sunNoLines());
        return sunBlurred(layer, grid, plane, texel, spin, sunNoLines(), found);
    }
    SunLines lines  = sunLinesOf(version, grid, lifted, face);
    SunSearch found = sunSearched(layer, grid, plane, texel, spin, lines);
    return sunBlurred(layer, grid, plane, texel, spin, lines, found);
}

float sunWorldVisibility(SunMapVersion version, vec3 voxels, vec3 normal, float slack, vec2 turn, SunFace face,
                         float pick) {
    vec3 at = voxels + sunMapShift(version);
    if (dot(at, version.toward.xyz) > version.toward.w) {
        return 1.0;
    }
    vec2 across = sunMapAcross(version, at);
    for (int cascade = 0; cascade < SUN_MAP_CASCADES; ++cascade) {
        vec4 grid  = version.cascades[cascade];
        float room = sunCascadeRoom(grid, across);
        if (room < 0.0) {
            continue;
        }
        int outer   = cascade + 1;
        bool farther = room < grid.w * SUN_MAP_BLEND && pick * grid.w * SUN_MAP_BLEND > room &&
                       outer < SUN_MAP_CASCADES && sunCascadeRoom(version.cascades[outer], across) >= 0.0;
        return sunCascadeVisibility(version, at, farther ? outer : cascade, normal, slack, turn, face);
    }
    return 1.0;
}

float sunModelVisibility(vec3 voxels, vec3 normal, float slack, vec2 turn) {
    SunMapVersion version = sunMap.models;
    vec4 rect = version.cascades[1];
    if (rect.z <= rect.x) {
        return 1.0;
    }
    vec4 grid      = version.cascades[0];
    vec3 at        = sunMapLifted(version, voxels + sunMapShift(version), normal, grid.z);
    vec2 texel     = (sunMapAcross(version, at) - grid.xy) / grid.z;
    float reach    = (sunMap.blur.y / grid.z) + SUN_MAP_MARGIN;
    if (!sunMapCovers(texel, -reach, rect)) {
        return 1.0;
    }
    SunPlane plane = sunPlaneOf(version, at, normal, slack);
    float layer     = float(version.anchor.w);
    mat2 spin       = sunSpin(turn);
    SunSearch found = sunSearched(layer, grid, plane, texel, spin, sunNoLines());
    return sunBlurred(layer, grid, plane, texel, spin, sunNoLines(), found);
}

const float SUN_MAP_AXIAL = 0.999;

vec3 sunReceiverNormal(vec3 normal, uint rayFlags) {
    vec3 along = abs(normal);
    if ((rayFlags & RAY_OFF_GRID) != 0u || max(along.x, max(along.y, along.z)) < SUN_MAP_AXIAL) {
        return normal;
    }
    return round(normal);
}

SunFace sunReceiverFace(vec3 voxels, vec3 normal, uint rayFlags, uint walls) {
    SunFace face = SunFace(false, 0, 0, ivec3(0), 0u);
    vec3 along   = abs(normal);
    if (walls == 0u || (rayFlags & RAY_OFF_GRID) != 0u || max(along.x, max(along.y, along.z)) < 0.5) {
        return face;
    }
    int axis    = along.x > 0.5 ? 0 : (along.y > 0.5 ? 1 : 2);
    face.u      = (axis + 1) % 3;
    face.v      = (axis + 2) % 3;
    face.host   = (ubo.occupancy_base.xyz << OCCUPANCY_CHUNK_SHIFT) + ivec3(floor(voxels - (0.5 * normal)));
    face.walls  = walls;
    face.walled = true;
    return face;
}

float sunMapShadow(vec3 voxels, vec3 surfaceNormal, uint rayFlags, uint walls, float viewDepth, ivec2 pixel,
                   vec3 toLight) {
    if (sunMap.viewed[0].up.w < 0.5) {
        return 1.0;
    }
    if (dot(surfaceNormal, toLight) <= 0.0) {
        return 0.0;
    }
    vec3 normal  = sunReceiverNormal(surfaceNormal, rayFlags);
    VoxelRay ray = voxelRayFrom(voxels, normal, viewDepth * ubo.light_grid.w, rayFlags);
    float angle  = VOXEL_RAY_TAU * interleavedGradient(vec2(pixel) + (5.588238 * sunMap.blur.w));
    vec2 turn    = vec2(cos(angle), sin(angle));
    float pick   = fract(interleavedGradient(vec2(pixel.yx) + (3.1415927 * sunMap.blur.w)) + 0.5);
    int which    = pick < sunMap.viewed[1].up.w ? 1 : 0;
    float sun    = sunWorldVisibility(sunMap.viewed[which], ray.origin, normal, ray.skip, turn,
                                      sunReceiverFace(voxels, normal, rayFlags, walls), fract(pick * 7.0));
    if (sun > 0.0) {
        sun *= sunModelVisibility(ray.origin, normal, ray.skip, turn);
    }
    return sun;
}
#endif
