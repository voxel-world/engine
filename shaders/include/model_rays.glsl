const float MODEL_RAY_FAR     = 1.0e30;
const float MODEL_RAY_STILL   = 1.0e-12;
const uint MODEL_RAY_COUNT_MASK = 255u;
const uint MODEL_RAY_SKIP_SHIFT = 8u;
const uint MODEL_RAY_SKIP_END   = 0xFFFFFFu;

struct ModelRayNode {
    vec3 low;
    uint first;
    vec3 high;
    uint count;
};

struct ModelRay {
    mat4 toModel;
    uvec4 volume;
};

layout(std430, set = MODEL_RAYS_SET, binding = 0) readonly buffer ModelRayNodes {
    uvec4 header;
    ModelRayNode nodes[];
} modelRayNodes;

layout(std430, set = MODEL_RAYS_SET, binding = 1) readonly buffer ModelRays {
    ModelRay items[];
} modelRays;

uint modelRaySkip = 0u;

#ifdef MODEL_RAYS_COUNT
uint modelRayNodesVisited   = 0u;
uint modelRayVolumesTested  = 0u;
uint modelRayVolumesEntered = 0u;
#endif

vec3 modelRayInverse(vec3 d) {
    vec3 far = mix(vec3(MODEL_RAY_FAR), vec3(-MODEL_RAY_FAR), lessThan(d, vec3(0.0)));
    return mix(1.0 / d, far, lessThan(abs(d), vec3(MODEL_RAY_STILL)));
}

float modelRayBox(vec3 low, vec3 high, vec3 origin, vec3 inverse, float reach) {
    vec3 a      = (low - origin) * inverse;
    vec3 b      = (high - origin) * inverse;
    vec3 near   = min(a, b);
    vec3 far    = max(a, b);
    float enter = max(max(near.x, near.y), max(near.z, 0.0));
    float leave = min(min(far.x, far.y), min(far.z, reach));
    return enter > leave ? -1.0 : enter;
}

float traceModelVolume(ModelRay model, vec3 origin, vec3 direction, float reach) {
    ivec3 size = ivec3(model.volume.x & 255u, (model.volume.x >> 8u) & 255u,
                       (model.volume.x >> 16u) & 255u);
    ModelVolume volume = ModelVolume(size, model.volume.y, uint(size.x + 31) >> 5u);

    vec3 o   = (model.toModel * vec4(origin, 1.0)).xyz;
    vec3 d   = (model.toModel * vec4(direction, 0.0)).xyz;
    vec3 inv = modelRayInverse(d);

    float t = modelRayBox(vec3(0.0), vec3(size), o, inv, reach);
#ifdef MODEL_RAYS_COUNT
    ++modelRayVolumesTested;
    modelRayVolumesEntered += t < 0.0 ? 0u : 1u;
#endif
    if (t < 0.0) {
        return -1.0;
    }

    ivec3 cell  = clamp(ivec3(floor(o + (d * t))), ivec3(0), size - 1);
    ivec3 step  = ivec3(mix(sign(d), vec3(0.0), lessThan(abs(d), vec3(MODEL_RAY_STILL))));
    vec3 edge   = vec3(cell + max(step, ivec3(0)));
    vec3 next   = mix((edge - o) * inv, vec3(MODEL_RAY_FAR), equal(step, ivec3(0)));
    vec3 delta  = mix(abs(inv), vec3(MODEL_RAY_FAR), equal(step, ivec3(0)));

    int limit = size.x + size.y + size.z + 3;
    for (int walked = 0; walked < limit; ++walked) {
        if (modelSolid(volume, cell, 0u) != 0u) {
            return t;
        }

        int axis = next.x <= next.y ? (next.x <= next.z ? 0 : 2) : (next.y <= next.z ? 1 : 2);
        t        = next[axis];
        if (t > reach) {
            return -1.0;
        }
        cell[axis] += step[axis];
        if (cell[axis] < 0 || cell[axis] >= size[axis]) {
            return -1.0;
        }
        next[axis] = t + delta[axis];
    }
    return -1.0;
}

float traceModelRaysUntil(vec3 origin, vec3 direction, float reach, bool anyHit) {
    if (modelRayNodes.header.x == 0u) {
        return -1.0;
    }

    vec3 inv   = modelRayInverse(direction);
    float best = reach;
    bool found = false;

    uint at = 0u;
    while (at != MODEL_RAY_SKIP_END) {
        ModelRayNode node = modelRayNodes.nodes[at];
#ifdef MODEL_RAYS_COUNT
        ++modelRayNodesVisited;
#endif
        uint models       = node.count & MODEL_RAY_COUNT_MASK;
        uint skip         = node.count >> MODEL_RAY_SKIP_SHIFT;
        if (modelRayBox(node.low, node.high, origin, inv, best) < 0.0) {
            at = skip;
            continue;
        }
        if (models == 0u) {
            at = node.first;
            continue;
        }
        at = skip;
        for (uint i = node.first; i < node.first + models; ++i) {
            if (modelRaySkip != 0u && modelRays.items[i].volume.z == modelRaySkip) {
                continue;
            }
            float hit = traceModelVolume(modelRays.items[i], origin, direction, best);
            if (hit >= 0.0 && hit < best) {
                best  = hit;
                found = true;
                if (anyHit) {
                    return best;
                }
            }
        }
    }
    return found ? best : -1.0;
}

float traceModelRays(vec3 origin, vec3 direction, float reach) {
    return traceModelRaysUntil(origin, direction, reach, false);
}

#ifdef MODEL_RAYS_LIGHTS
layout(std430, set = MODEL_RAYS_SET, binding = 2) readonly buffer ModelLightSpans {
    uvec2 items[];
} modelLightSpans;

layout(std430, set = MODEL_RAYS_SET, binding = 3) readonly buffer ModelLightBoxes {
    ModelRayNode items[];
} modelLightBoxes;

bool modelLightBlocked(uint light, vec3 origin, vec3 direction, float reach) {
    uvec2 span = modelLightSpans.items[light];
    vec3 inv   = modelRayInverse(direction);
    uint at    = span.y == 0u ? MODEL_RAY_SKIP_END : span.x;
    while (at != MODEL_RAY_SKIP_END) {
        ModelRayNode node = modelLightBoxes.items[at];
#ifdef MODEL_RAYS_COUNT
        ++modelRayNodesVisited;
#endif
        uint skip = node.count >> MODEL_RAY_SKIP_SHIFT;
        if (modelRayBox(node.low, node.high, origin, inv, reach) < 0.0) {
            at = skip;
            continue;
        }
        if ((node.count & MODEL_RAY_COUNT_MASK) == 0u) {
            at = node.first;
            continue;
        }
        at = skip;
        if (traceModelVolume(modelRays.items[node.first], origin, direction, reach) >= 0.0) {
            return true;
        }
    }
    return false;
}
#endif
