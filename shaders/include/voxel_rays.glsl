#include "voxel_ray_zone.glsl"
#include "leaf_sway.glsl"

const float VOXEL_RAY_LIFT        = 0.02;
const float VOXEL_RAY_LIFT_GROWTH = 2.0e-4;
const float VOXEL_RAY_SNAP        = 0.04;
const float VOXEL_RAY_AXIAL       = 0.999;
const float VOXEL_RAY_TAU         = 6.28318530718;
const float VOXEL_RAY_STILL       = 1.5;
const float VOXEL_RAY_NEVER       = 1.0e30;
const int VOXEL_RAY_SWAY_CELL     = 2;

struct VoxelRay {
    vec3 origin;
    float still;
};

struct VoxelHit {
    bool blocked;
    float distance;
    int level;
};

VoxelRay voxelRayFrom(vec3 voxels, vec3 normal, float eyeDistance, uint rayFlags) {
    vec3 along = abs(normal);
    int axis   = along.x > along.y ? (along.x > along.z ? 0 : 2) : (along.y > along.z ? 1 : 2);

    vec3 at     = voxels;
    bool sways  = (rayFlags & RAY_SWAYS) != 0u;
    if (sways) {
        at -= leafSwayInGrid(voxels, ubo.light_grid.xyz, ubo.light_grid.w, ubo.wind);
    }
    if ((rayFlags & RAY_OFF_GRID) == 0u && along[axis] > VOXEL_RAY_AXIAL) {
        float plane = round(at[axis]);
        if (abs(at[axis] - plane) < VOXEL_RAY_SNAP) {
            at[axis] = plane;
        }
    }

    float lift = VOXEL_RAY_LIFT + (eyeDistance * VOXEL_RAY_LIFT_GROWTH);
    return VoxelRay(at + (normal * lift), sways ? VOXEL_RAY_NEVER : VOXEL_RAY_STILL);
}

OccupancyHit marchSwayingOccupancy(ivec3 baseChunk, vec3 origin, vec3 direction, float maxDistance,
                                   float still) {
    const float never = 1.0e30;

    ivec3 baseVoxel = baseChunk << OCCUPANCY_CHUNK_SHIFT;

    float travelled = 0.0;
    int entryAxis   = -1;
    bvec3 moving    = notEqual(direction, vec3(0.0));
    vec3 inverse    = 1.0 / mix(vec3(1.0), direction, moving);
    vec3 ahead      = vec3(greaterThan(direction, vec3(0.0)));

    ivec3 knownChunk = ivec3(-2147483647);
    bvec3 known      = bvec3(false);
    int finest       = -1;

    ivec3 swayCell = ivec3(-2147483647);
    vec3 shift     = vec3(0.0);

    int taken = 0;
    for (; taken < OCCUPANCY_STEP_LIMIT; ++taken) {
        vec3 at     = origin + (direction * travelled);
        ivec3 voxel = baseVoxel + ivec3(floor(at));

        ivec3 chunk = voxel >> OCCUPANCY_CHUNK_SHIFT;

        if (chunk != knownChunk) {
            known = bvec3(occupancyKnows(chunk, 0), occupancyKnows(chunk, 1), occupancyKnows(chunk, 2));
            finest     = known.x ? 0 : (known.y ? 1 : (known.z ? 2 : -1));
            knownChunk = chunk;
        }

        float box  = OCCUPANCY_CHUNK;
        vec3 start = at;
        uint coarse = known.z ? occupancyBrickAt(voxel, 2) : 1u;
        if (finest >= 0 && finest < 2 && coarse == 0u) {
            box = float(2 << 2);
        } else if (finest >= 0) {
            uint sway = finest == 0 && travelled >= still ? occupancySwayAt(voxel) : 0u;
            ivec3 cell = voxel >> VOXEL_RAY_SWAY_CELL;
            if (((sway >> occupancyBrickBit(cell)) & 1u) != 0u) {
                if (cell != swayCell) {
                    swayCell     = cell;
                    vec3 centre  = vec3((cell << VOXEL_RAY_SWAY_CELL) - baseVoxel) + 2.0;
                    shift        = leafSwayNear(centre, ubo.light_grid.xyz, ubo.light_grid.w, ubo.wind);
                }
                start      = at - shift;
                ivec3 rest = baseVoxel + ivec3(floor(start));
                if (((occupancyBrickAt(rest, 0) >> occupancyBrickBit(rest)) & 1u) != 0u) {
                    return OccupancyHit(true, rest, 0, entryAxis, travelled, taken);
                }
                box = 1.0;
            } else {
                uint middle = known.y ? occupancyBrickAt(voxel, 1) : 1u;
                uint fine   = finest == 0 ? occupancyBrickAt(voxel, 0) : 1u;
                if (finest < 1 && middle == 0u) {
                    box = float(2 << 1);
                } else {
                    uint brick  = finest == 0 ? fine : finest == 1 ? middle : coarse;
                    ivec3 fined = voxel >> finest;
                    if (brick == 0u) {
                        box = float(2 << finest);
                    } else if (((brick >> occupancyBrickBit(fined)) & 1u) != 0u) {
                        return OccupancyHit(true, voxel, finest, entryAxis, travelled, taken);
                    } else {
                        box = float(1 << finest);
                    }
                }
                if (sway != 0u) {
                    box = min(box, float(1 << VOXEL_RAY_SWAY_CELL));
                }
            }
        }

        vec3 wall      = (floor(start * (1.0 / box)) + ahead) * box;
        vec3 reaches   = mix(vec3(never), (wall - start) * inverse, moving);
        float leavesAt = min(reaches.x, min(reaches.y, reaches.z));
        if (leavesAt < never) {
            entryAxis = reaches.x == leavesAt ? 0 : (reaches.y == leavesAt ? 1 : 2);
        }

        travelled = max(travelled + leavesAt, travelled) + OCCUPANCY_NUDGE;
        if (travelled > maxDistance) {
            break;
        }
    }

    return OccupancyHit(false, ivec3(0), 0, -1, maxDistance, taken);
}

const int VOXEL_HIT_MODEL = -2;

VoxelHit traceVoxelRay(VoxelRay ray, vec3 direction, float reach) {
    OccupancyHit hit =
        marchSwayingOccupancy(ubo.occupancy_base.xyz, ray.origin, direction, reach, ray.still);
#ifdef VOXEL_RAYS_MODELS
    float model = traceModelRays(ray.origin, direction, hit.found ? hit.distance : reach);
    if (model >= 0.0) {
        return VoxelHit(true, model, VOXEL_HIT_MODEL);
    }
#endif
    return VoxelHit(hit.found, hit.distance, hit.found ? hit.level : -1);
}

bool voxelRayBlocked(VoxelRay ray, vec3 direction, float reach) {
    OccupancyHit hit =
        marchSwayingOccupancy(ubo.occupancy_base.xyz, ray.origin, direction, reach, ray.still);
    if (hit.found) {
        return true;
    }
#ifdef VOXEL_RAYS_MODELS
    return traceModelRaysUntil(ray.origin, direction, reach, true) >= 0.0;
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

float interleavedGradient(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

vec2 raySequence(uint frame) {
    return fract(vec2(0.7548776662, 0.5698402910) * float(frame & 4095u));
}

vec2 rayNoise(ivec2 pixel, uint frame, uint dimension) {
    vec2 shift   = vec2(float(dimension) * 47.0, float(dimension) * 17.0);
    vec2 own     = vec2(interleavedGradient(vec2(pixel) + shift),
                        interleavedGradient(vec2(pixel.yx) + shift + vec2(23.0, 61.0)));
    return fract(own + raySequence(frame));
}
