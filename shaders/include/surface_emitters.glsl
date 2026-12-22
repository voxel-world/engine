const uint EMITTER_SOLID        = 0u;
const uint EMITTER_CARRIED      = 1u;
const uint EMITTER_PLACED       = 2u;
const float SURFACE_NEAR_SHARE  = 0.25;
const float SURFACE_TARGET_FILL = 0.7;
const float SURFACE_FLAME_FILL  = 0.4;
const float SURFACE_FACE_FILL   = 0.98;
const float SURFACE_FACE_LIFT   = 0.02;

uint randomState;

float randomNext() {
    randomState = (randomState * 747796405u) + 2891336453u;
    uint word   = ((randomState >> ((randomState >> 28u) + 4u)) ^ randomState) * 277803737u;
    return float(((word >> 22u) ^ word) >> 8u) * (1.0 / 16777216.0);
}

float emitterReaches(SurfaceEmitter emitter, vec3 point, vec3 normal) {
    vec3 toward  = emitter.position - point;
    vec3 outside = max(abs(toward) - emitter.halfSize, vec3(0.0));
    float apart  = dot(outside, outside);
    float range  = emitter.range * emitter.range;
    if (apart >= range) {
        return 0.0;
    }
    float side   = dot(normal, toward) + dot(abs(normal), emitter.halfSize);
    bool open    = dot(normal, normal) < 0.5;
    float facing = open ? 1.0 : clamp(side * inversesqrt(max(dot(toward, toward), 0.25)), 0.0, 1.0);
    float window = 1.0 - (apart / range);
    float near   = emitter.range * SURFACE_NEAR_SHARE;
    return emitter.power * facing * window * window / (1.0 + (apart / (near * near)));
}

bool emitterFacePoint(SurfaceEmitter emitter, vec3 within, vec3 point, out vec3 target) {
    vec3 apart  = point - emitter.position;
    vec3 side   = mix(vec3(-1.0), vec3(1.0), greaterThanEqual(apart, vec3(0.0)));
    vec3 beyond = abs(apart) - emitter.halfSize;
    float fill  = min(SURFACE_TARGET_FILL * push.tune.z, SURFACE_FACE_FILL);
    vec3 spread = emitter.halfSize * fill * ((vec3(within.x, fract(within.x + within.y), within.y) * 2.0) - 1.0);
    vec3 worth  = vec3(0.0);
    for (int axis = 0; axis < 3; ++axis) {
        if (beyond[axis] <= 0.0) {
            continue;
        }
        vec3 outside  = emitter.position + spread;
        outside[axis] = emitter.position[axis] + (side[axis] * (emitter.halfSize[axis] + 0.5));
        if (!surfaceSolid(ivec3(floor(outside)))) {
            worth[axis] = beyond[axis] * emitter.halfSize[(axis + 1) % 3] * emitter.halfSize[(axis + 2) % 3];
        }
    }
    float whole = worth.x + worth.y + worth.z;
    if (whole <= 0.0) {
        return false;
    }
    int face = worth.x >= worth.y ? (worth.x >= worth.z ? 0 : 2) : (worth.y >= worth.z ? 1 : 2);
    if (push.tune.z > 0.0) {
        float drawn = within.z * whole;
        face        = drawn < worth.x ? 0 : drawn < worth.x + worth.y ? 1 : 2;
    }
    target       = emitter.position + spread;
    target[face] = emitter.position[face] + (side[face] * (emitter.halfSize[face] + SURFACE_FACE_LIFT));
    return true;
}

bool emitterOpen;

bool emitterShown(SurfaceEmitter emitter, vec3 within, vec3 point, vec3 normal, vec3 base, float still, bool models, bool terrain) {
    emitterOpen = false;
    bool solid  = emitter.kind == EMITTER_SOLID;
    vec3 target = emitter.position +
                  (emitter.halfSize * min(SURFACE_FLAME_FILL * push.tune.z, 1.0) * ((within * 2.0) - 1.0));
    if (solid && !emitterFacePoint(emitter, within, point, target)) {
        return false;
    }
    vec3 toward = target - point;
    if (dot(toward, normal) <= 0.0) {
        toward -= normal * (dot(toward, normal) - 0.05);
    }
    float apart = length(toward);
    vec3 along  = toward / max(apart, 1.0e-4);
    float reach = apart - (emitter.kind == EMITTER_PLACED ? 1.2 : solid ? 0.0 : 0.05);
    if (reach <= 0.0) {
        emitterOpen = true;
        return true;
    }
    vec3 origin = point - base;
    if (terrain && marchSwayingOccupancy(ubo.occupancy_base.xyz, origin, along, reach, still).found) {
        return false;
    }
    emitterOpen = true;
    if (!models) {
        return true;
    }
    return emitter.kind == EMITTER_CARRIED ? !modelLightBlocked(emitter.light, origin, along, reach)
                                           : traceModelRaysUntil(origin, along, reach, true) < 0.0;
}
