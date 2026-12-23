#ifndef LEAF_REST_GLSL
#define LEAF_REST_GLSL

#include "leaf_sway.glsl"

const float LEAF_REST_SLACK = 0.05;
const float LEAF_REST_CLEAR = 0.002;

vec3 leafRest(vec3 voxels, vec3 normal, uint rayFlags) {
    if ((rayFlags & RAY_SWAYS) == 0u) {
        return voxels;
    }
    vec3 nearly = voxels - leafSwayNear(voxels, ubo.voxel_grid.xyz, ubo.voxel_grid.w, ubo.wind);
    vec3 rest   = voxels - leafSwayInGrid(nearly, ubo.voxel_grid.xyz, ubo.voxel_grid.w, ubo.wind);

    vec3 air    = rest + (normal * 0.5) + baseVoxels();
    ivec3 front = ivec3(floor(air));
    if (!occupancyNear(front) || !occupancySolid(front)) {
        return rest;
    }
    vec3 past  = air - round(air);
    vec3 depth = abs(past) + abs(normal);
    int axis   = depth.x < depth.y ? (depth.x < depth.z ? 0 : 2) : (depth.y < depth.z ? 1 : 2);
    if (depth[axis] < LEAF_REST_SLACK) {
        rest[axis] -= past[axis] + (past[axis] < 0.0 ? -LEAF_REST_CLEAR : LEAF_REST_CLEAR);
    }
    return rest;
}

#endif
