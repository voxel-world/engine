#include "voxel_ray_zone.glsl"

const float VOXEL_RAY_LIFT        = 0.02;
const float VOXEL_RAY_LIFT_GROWTH = 2.0e-4;
const float VOXEL_RAY_SNAP        = 0.04;
const float VOXEL_RAY_AXIAL       = 0.999;
const float VOXEL_RAY_SWAY_SKIP   = 1.5;
const float VOXEL_RAY_TAU         = 6.28318530718;

struct VoxelRay {
    vec3 origin;
    float skip;
};

struct VoxelHit {
    bool blocked;
    float distance;
    int level;
};

VoxelRay voxelRayFrom(vec3 voxels, vec3 normal, float eyeDistance, uint rayFlags) {
    vec3 along = abs(normal);
    int axis   = along.x > along.y ? (along.x > along.z ? 0 : 2) : (along.y > along.z ? 1 : 2);

    vec3 at = voxels;
    if ((rayFlags & RAY_OFF_GRID) == 0u && along[axis] > VOXEL_RAY_AXIAL) {
        float plane = round(at[axis]);
        if (abs(at[axis] - plane) < VOXEL_RAY_SNAP) {
            at[axis] = plane;
        }
    }

    float lift = VOXEL_RAY_LIFT + (eyeDistance * VOXEL_RAY_LIFT_GROWTH);
    float skip = (rayFlags & RAY_SWAYS) != 0u ? VOXEL_RAY_SWAY_SKIP : 0.0;
    return VoxelRay(at + (normal * lift), skip);
}

const int VOXEL_HIT_MODEL = -2;

VoxelHit traceVoxelRay(VoxelRay ray, vec3 direction, float reach) {
    if (reach <= ray.skip) {
        return VoxelHit(false, reach, -1);
    }

    vec3 start       = ray.origin + (direction * ray.skip);
    OccupancyHit hit = marchOccupancy(ubo.occupancy_base.xyz, start, direction, reach - ray.skip, 0);
#ifdef VOXEL_RAYS_MODELS
    float model = traceModelRays(start, direction, hit.found ? hit.distance : reach - ray.skip);
    if (model >= 0.0) {
        return VoxelHit(true, model + ray.skip, VOXEL_HIT_MODEL);
    }
#endif
    return VoxelHit(hit.found, hit.distance + ray.skip, hit.found ? hit.level : -1);
}

bool voxelRayBlocked(VoxelRay ray, vec3 direction, float reach) {
    if (reach <= ray.skip) {
        return false;
    }

    vec3 start       = ray.origin + (direction * ray.skip);
    OccupancyHit hit = marchOccupancy(ubo.occupancy_base.xyz, start, direction, reach - ray.skip, 0);
    if (hit.found) {
        return true;
    }
#ifdef VOXEL_RAYS_MODELS
    return traceModelRaysUntil(start, direction, reach - ray.skip, true) >= 0.0;
#else
    return false;
#endif
}

mat3 voxelRayBasis(vec3 axis) {
    vec3 helper = abs(axis.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 across = normalize(cross(helper, axis));
    return mat3(across, cross(axis, across), axis);
}

vec3 discDirection(vec3 axis, float cosRadius, vec2 xi) {
    float cosTheta = 1.0 - (xi.x * (1.0 - cosRadius));
    float sinTheta = sqrt(max(1.0 - (cosTheta * cosTheta), 0.0));
    float phi      = VOXEL_RAY_TAU * xi.y;
    return voxelRayBasis(axis) * vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
}

vec3 cosineDirection(vec3 normal, vec2 xi) {
    float radius = sqrt(xi.x);
    float phi    = VOXEL_RAY_TAU * xi.y;
    float up     = sqrt(max(1.0 - xi.x, 0.0));
    return voxelRayBasis(normal) * vec3(cos(phi) * radius, sin(phi) * radius, up);
}

float interleavedGradient(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

uvec2 rayHash(uvec2 seed) {
    uvec2 v  = (seed * 1664525u) + 1013904223u;
    v.x     += v.y * 1664525u;
    v.y     += v.x * 1664525u;
    v       ^= v >> 16u;
    v.x     += v.y * 1664525u;
    v.y     += v.x * 1664525u;
    v       ^= v >> 16u;
    return v;
}

vec2 raySequence(uint frame) {
    return fract(vec2(0.7548776662, 0.5698402910) * float(frame & 4095u));
}

vec2 cellNoise(ivec2 cell, uint frame, uint dimension) {
    uvec2 hashed = rayHash(uvec2(cell) + uvec2(dimension * 7919u, dimension * 104729u));
    vec2 own     = vec2(hashed >> 8u) / 16777216.0;
    return fract(own + raySequence(frame));
}

vec2 rayNoise(ivec2 pixel, uint frame, uint dimension) {
    vec2 shift   = vec2(float(dimension) * 47.0, float(dimension) * 17.0);
    vec2 own     = vec2(interleavedGradient(vec2(pixel) + shift),
                        interleavedGradient(vec2(pixel.yx) + shift + vec2(23.0, 61.0)));
    return fract(own + raySequence(frame));
}
