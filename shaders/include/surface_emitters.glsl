const uint EMITTER_SOLID        = 0u;
const uint EMITTER_CARRIED      = 1u;
const uint EMITTER_PLACED       = 2u;
const float SURFACE_NEAR_SHARE  = 0.25;
const float SURFACE_TARGET_FILL = 0.7;
const float SURFACE_FLAME_FILL  = 0.4;
const float SURFACE_FACE_FILL   = 0.98;
const float SURFACE_FACE_LIFT   = 0.02;
const float SURFACE_SHADE_LEAST = 0.25;
const float SURFACE_AIM_AHEAD   = 0.5;

const float SURFACE_KNEE        = 1.0;
const float SURFACE_FILL_BEHIND = 0.6;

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

float surfaceCompressed(float light) {
    return light <= SURFACE_KNEE ? light : SURFACE_KNEE + (1.0 - exp(SURFACE_KNEE - light));
}

vec2 surfaceOpen(SurfaceEmitter emitter, vec3 point, vec3 normal, float share) {
    float open = max(emitterReaches(emitter, point, vec3(0.0)) - share, 0.0);
    float lean = dot(normal, normalize(emitter.position - point + (normal * 1.0e-4)));
    return vec2(open, open * mix(1.0, SURFACE_FILL_BEHIND, clamp(-lean, 0.0, 1.0)));
}

vec3 emitterNearest(SurfaceEmitter emitter, vec3 point, vec3 normal, int face, float height) {
    vec3 room   = max(emitter.halfSize - 0.5, vec3(0.0));
    vec3 wanted = point + (normal * min(height, SURFACE_AIM_AHEAD)) - emitter.position;
    wanted[face] = 0.0;
    return clamp(wanted, -room, room);
}

float emitterWidth(SurfaceEmitter emitter) {
    return float(emitter.body >> 16u) * 0.25;
}

uint emitterBody(SurfaceEmitter emitter) {
    return emitter.body & 0xFFFFu;
}

float emitterApart(SurfaceEmitter emitter, vec3 point) {
    vec3 outside = max(abs(emitter.position - point) - emitter.halfSize, vec3(0.0));
    return dot(outside, outside);
}

bool emitterFacePoint(SurfaceEmitter emitter, vec3 within, vec3 point, vec3 normal, out vec3 target) {
    vec3 apart  = point - emitter.position;
    vec3 side   = mix(vec3(-1.0), vec3(1.0), greaterThanEqual(apart, vec3(0.0)));
    vec3 beyond = abs(apart) - emitter.halfSize;
    float fill  = min(SURFACE_TARGET_FILL * push.tune.z, SURFACE_FACE_FILL);
    vec3 spread = emitter.halfSize * fill * ((vec3(within.x, fract(within.x + within.y), within.y) * 2.0) - 1.0);
    vec3 worth  = vec3(0.0);
    vec3 aims[3] = vec3[3](spread, spread, spread);
    bool sharp   = push.tune.z <= 0.0;
    bool compact = all(lessThanEqual(emitter.halfSize, vec3(0.75)));
    for (int axis = 0; axis < 3; ++axis) {
        if (beyond[axis] <= 0.0) {
            continue;
        }
        float beside  = emitter.position[axis] + (side[axis] * (emitter.halfSize[axis] + 0.5));
        vec3 outside  = emitter.position + spread;
        bool shines   = false;
        if (sharp && compact) {
            vec3 room  = emitter.halfSize * SURFACE_FACE_FILL;
            aims[axis] = clamp(apart * (emitter.halfSize[axis] / abs(apart[axis])), -room, room);
        } else if (sharp) {
            aims[axis]    = emitterNearest(emitter, point, normal, axis, beyond[axis]);
            outside       = emitter.position + aims[axis];
            outside[axis] = beside;
            shines        = !surfaceSolid(ivec3(floor(outside)));
            aims[axis]    = shines ? aims[axis] : spread;
            outside       = emitter.position + spread;
        }
        outside[axis] = beside;
        if (shines || !surfaceSolid(ivec3(floor(outside)))) {
            worth[axis] = sharp && compact
                              ? abs(apart[axis]) / emitter.halfSize[axis]
                              : beyond[axis] * emitter.halfSize[(axis + 1) % 3] * emitter.halfSize[(axis + 2) % 3];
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
    target       = emitter.position + aims[face];
    target[face] = emitter.position[face] + (side[face] * (emitter.halfSize[face] + SURFACE_FACE_LIFT));
    return true;
}

bool emitterOpen;

float emitterShown(SurfaceEmitter emitter, vec3 within, vec3 point, vec3 normal, vec3 base, float still, bool models, bool terrain) {
    emitterOpen = false;
    bool solid  = emitter.kind == EMITTER_SOLID;
    vec3 target = emitter.position +
                  (emitter.halfSize * min(SURFACE_FLAME_FILL * push.tune.z, 1.0) * ((within * 2.0) - 1.0));
    if (solid && !emitterFacePoint(emitter, within, point, normal, target)) {
        return 0.0;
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
        return 1.0;
    }
    vec3 origin = point - base;
    if (terrain && marchSwayingOccupancy(ubo.occupancy_base.xyz, origin, along, reach, still).found) {
        return 0.0;
    }
    emitterOpen = true;
    if (!models) {
        return 1.0;
    }
    bool blocked = emitter.kind == EMITTER_CARRIED ? modelLightBlocked(emitter.light, origin, along, reach)
                                                   : traceModelRaysUntil(origin, along, reach, true) >= 0.0;
    if (!blocked) {
        return 1.0;
    }
    float width = solid && push.tune.z <= 0.0 ? emitterWidth(emitter) : 0.0;
    float field = mix(1.0, uintBitsToFloat(push.rays.w), min(width, 1.0));
    return 1.0 - (field * max(apart / (apart + width), SURFACE_SHADE_LEAST));
}
