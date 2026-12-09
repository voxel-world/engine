const int LIGHT_TREE_TABLE_SIDE = 16;
const int LIGHT_TREE_CHUNK      = 64;
const uint EMITTER_NODE_LEAF    = 0x80000000u;
const uint EMITTER_COUNT_MASK   = 0x7FFFFFFFu;
const float FULL_EMISSION       = 16.0;
const float LIGHT_TREE_FALLOFF  = 1.0;
const float LIGHT_FULL_RANGE    = FULL_EMISSION / LIGHT_TREE_FALLOFF;

struct EmitterNode {
    vec3 low;
    uint first;
    vec3 high;
    uint count;
    float power[6];
    float reach;
    uint faces;
};

struct EmitterFace {
    ivec3 cell;
    uint facing;
    uint level;
};

struct LightReceiver {
    vec3 low;
    vec3 high;
    vec3 normal;
    bool oriented;
};

struct LightTreeSample {
    bool found;
    uint face;
    ivec3 chunk;
    float pdf;
    float light;
};

layout(set = LIGHT_TREE_SET, binding = 0, std430) readonly buffer EmitterTable {
    ivec4 window;
    uint roots[];
} emitterTable;

layout(set = LIGHT_TREE_SET, binding = 1, std430) readonly buffer EmitterNodes {
    EmitterNode items[];
} emitterNodes;

layout(set = LIGHT_TREE_SET, binding = 2, std430) readonly buffer EmitterFaces {
    uint items[];
} emitterFaces;

uint lightRandomHash(uint value) {
    uint state = (value * 747796405u) + 2891336453u;
    uint word  = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

uint lightRandomSeed(uint a, uint b, uint c) {
    return lightRandomHash(a ^ lightRandomHash(b ^ lightRandomHash(c)));
}

float lightRandomNext(inout uint state) {
    state     = (state * 747796405u) + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    word      = (word >> 22u) ^ word;
    return float(word >> 8u) * (1.0 / 16777216.0);
}

EmitterFace unpackEmitterFace(uint packed) {
    EmitterFace face;
    face.cell   = ivec3(int(packed & 63u), int((packed >> 6u) & 63u), int((packed >> 12u) & 63u));
    face.facing = (packed >> 18u) & 7u;
    face.level  = (packed >> 21u) & 255u;
    return face;
}

vec3 emitterFacing(uint facing) {
    vec3 normal = vec3(0.0);
    normal[facing >> 1u] = (facing & 1u) == 0u ? 1.0 : -1.0;
    return normal;
}

LightReceiver lightReceiverAt(vec3 point, vec3 normal) {
    return LightReceiver(point, point, normal, true);
}

LightReceiver lightReceiverOver(vec3 low, vec3 high) {
    return LightReceiver(low, high, vec3(0.0), false);
}

float emitterFaceLight(EmitterFace face, ivec3 chunk, LightReceiver receiver, float falloff) {
    float reach    = float(face.level) / falloff;
    vec3 facing    = emitterFacing(face.facing);
    vec3 centre    = vec3((chunk * LIGHT_TREE_CHUNK) + face.cell) + 0.5 + (facing * 0.5);
    float strength = float(face.level) / FULL_EMISSION;

    if (receiver.oriented) {
        vec3 apart   = receiver.low - centre;
        float square = dot(apart, apart);
        float far    = sqrt(square);
        if (far >= reach || far <= 0.0) {
            return 0.0;
        }

        float leaving  = dot(apart, facing) / far;
        float arriving = -dot(apart, receiver.normal) / far;
        if (leaving <= 0.0 || arriving <= 0.0) {
            return 0.0;
        }

        float fraction = far / reach;
        float fade     = 1.0 - (fraction * fraction);
        return strength * leaving * arriving * fade * fade / max(square, 1.0);
    }

    vec3 outside  = max(max(receiver.low - centre, vec3(0.0)), centre - receiver.high);
    float nearest = sqrt(dot(outside, outside));
    if (nearest >= reach) {
        return 0.0;
    }
    vec3 frontBox = max(facing * receiver.low, facing * receiver.high);
    if ((frontBox.x + frontBox.y + frontBox.z) - dot(facing, centre) <= 0.0) {
        return 0.0;
    }

    vec3 apart     = ((receiver.low + receiver.high) * 0.5) - centre;
    float square   = max(dot(apart, apart), 1.0);
    float leaving  = max(dot(apart, facing) / sqrt(square), 0.25);
    float fraction = nearest / reach;
    float fade     = 1.0 - (fraction * fraction);
    return strength * leaving * fade * fade / square;
}

float emitterNodeImportance(EmitterNode node, LightReceiver receiver) {
    vec3 outside  = max(max(node.low - receiver.high, vec3(0.0)), receiver.low - node.high);
    float nearest = dot(outside, outside);
    vec3 reachBox = max(receiver.normal * node.low, receiver.normal * node.high);
    float reached = (reachBox.x + reachBox.y + reachBox.z) - dot(receiver.normal, receiver.low);
    if (nearest >= node.reach * node.reach || (receiver.oriented && reached <= 0.0)) {
        return 0.0;
    }

    float facing = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
        if (receiver.high[axis] > node.low[axis]) {
            facing += node.power[axis * 2];
        }
        if (receiver.low[axis] < node.high[axis]) {
            facing += node.power[(axis * 2) + 1];
        }
    }

    vec3 middle  = (node.low + node.high) * 0.5;
    vec3 span    = node.high - node.low;
    vec3 apart   = ((receiver.low + receiver.high) * 0.5) - middle;
    float square = max(max(dot(apart, apart), dot(span, span) * 0.25), 1.0);
    return facing / square;
}

uint lightTreeCell(ivec3 chunk) {
    ivec3 wrapped = ((chunk % LIGHT_TREE_TABLE_SIDE) + LIGHT_TREE_TABLE_SIDE) % LIGHT_TREE_TABLE_SIDE;
    return uint(wrapped.x + (LIGHT_TREE_TABLE_SIDE * (wrapped.y + (LIGHT_TREE_TABLE_SIDE * wrapped.z))));
}

uint lightTreeRoot(ivec3 chunk) {
    ivec3 apart = abs(chunk - emitterTable.window.xyz);
    if (max(apart.x, max(apart.y, apart.z)) > emitterTable.window.w) {
        return 0u;
    }
    return emitterTable.roots[lightTreeCell(chunk)];
}

ivec3 lightReceiverHome(LightReceiver receiver) {
    return ivec3(floor(((receiver.low + receiver.high) * 0.5) / float(LIGHT_TREE_CHUNK)));
}

ivec3 lightTreeNear(ivec3 home, int index) {
    return home + ivec3(index % 3, (index / 3) % 3, index / 9) - 1;
}

float lightTreeRootWeight(LightReceiver receiver) {
    ivec3 home  = lightReceiverHome(receiver);
    float total = 0.0;
    for (int index = 0; index < 27; ++index) {
        uint entry = lightTreeRoot(lightTreeNear(home, index));
        if (entry != 0u) {
            total += emitterNodeImportance(emitterNodes.items[entry - 1u], receiver);
        }
    }
    return total;
}

LightTreeSample sampleLightTree(LightReceiver receiver, float falloff, inout uint random) {
    LightTreeSample result;
    result.found = false;
    result.face  = 0u;
    result.chunk = ivec3(0);
    result.pdf   = 0.0;
    result.light = 0.0;

    float total = lightTreeRootWeight(receiver);
    if (total <= 0.0) {
        return result;
    }

    ivec3 home      = lightReceiverHome(receiver);
    float threshold = lightRandomNext(random) * total;
    uint nodeIndex  = 0u;
    float weight    = 0.0;
    ivec3 chunk     = home;
    for (int index = 0; index < 27; ++index) {
        ivec3 near = lightTreeNear(home, index);
        uint entry = lightTreeRoot(near);
        if (entry == 0u || threshold < 0.0) {
            continue;
        }
        float here = emitterNodeImportance(emitterNodes.items[entry - 1u], receiver);
        if (here <= 0.0) {
            continue;
        }
        nodeIndex = entry - 1u;
        weight    = here;
        chunk     = near;
        threshold -= here;
    }

    float pdf = weight / total;
    while ((emitterNodes.items[nodeIndex].count & EMITTER_NODE_LEAF) == 0u) {
        uint first = emitterNodes.items[nodeIndex].first;
        uint count = emitterNodes.items[nodeIndex].count;

        float child[8];
        float sum = 0.0;
        for (uint index = 0u; index < count; ++index) {
            child[index] = emitterNodeImportance(emitterNodes.items[first + index], receiver);
            sum += child[index];
        }
        if (sum <= 0.0) {
            return result;
        }

        uint chosen = count - 1u;
        float left  = lightRandomNext(random) * sum;
        for (uint index = 0u; index < count; ++index) {
            if (left < child[index]) {
                chosen = index;
                break;
            }
            left -= child[index];
        }
        pdf *= child[chosen] / sum;
        nodeIndex = first + chosen;
    }

    uint first = emitterNodes.items[nodeIndex].first;
    uint count = emitterNodes.items[nodeIndex].count & EMITTER_COUNT_MASK;
    float sum  = 0.0;
    float kept = 0.0;
    uint face  = 0u;
    for (uint index = 0u; index < count; ++index) {
        float light = emitterFaceLight(
            unpackEmitterFace(emitterFaces.items[first + index]), chunk, receiver, falloff
        );
        if (light <= 0.0) {
            continue;
        }
        sum += light;
        if (lightRandomNext(random) * sum < light) {
            kept = light;
            face = first + index;
        }
    }
    if (sum <= 0.0) {
        return result;
    }

    result.found = true;
    result.face  = face;
    result.chunk = chunk;
    result.pdf   = pdf * (kept / sum);
    result.light = kept;
    return result;
}

float lightTreeExact(LightReceiver receiver, float falloff) {
    ivec3 home  = lightReceiverHome(receiver);
    float total = 0.0;
    uint stack[48];
    for (int index = 0; index < 27; ++index) {
        ivec3 chunk = lightTreeNear(home, index);
        uint entry  = lightTreeRoot(chunk);
        if (entry == 0u) {
            continue;
        }

        int depth      = 0;
        stack[depth++] = entry - 1u;
        while (depth > 0) {
            EmitterNode node = emitterNodes.items[stack[--depth]];
            if (emitterNodeImportance(node, receiver) <= 0.0) {
                continue;
            }
            uint count = node.count & EMITTER_COUNT_MASK;
            if ((node.count & EMITTER_NODE_LEAF) == 0u) {
                for (uint child = 0u; child < count; ++child) {
                    stack[depth++] = node.first + child;
                }
                continue;
            }
            for (uint face = 0u; face < count; ++face) {
                total += emitterFaceLight(
                    unpackEmitterFace(emitterFaces.items[node.first + face]), chunk, receiver,
                    falloff
                );
            }
        }
    }
    return total;
}
