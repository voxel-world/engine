const uint DIRECT_LIGHT_NONE    = 0x40000000u;
const uint DIRECT_LIGHT_DYNAMIC = 0x80000000u;

struct Reservoir {
    uvec4 light;
    vec4 state;
};

struct ReservoirBuild {
    uvec4 light;
    float chosen;
    float sum;
    float count;
};

uvec4 directLightNone() {
    return uvec4(0u, 0u, 0u, DIRECT_LIGHT_NONE);
}

uvec4 directLightFace(ivec3 cell, uint facing, uint level) {
    return uvec4(uvec3(cell), facing | (level << 3u));
}

uvec4 directLightDynamic(uint index) {
    return uvec4(index, 0u, 0u, DIRECT_LIGHT_DYNAMIC);
}

bool directLightIsNone(uvec4 light) {
    return light.w == DIRECT_LIGHT_NONE;
}

bool directLightIsDynamic(uvec4 light) {
    return (light.w & DIRECT_LIGHT_DYNAMIC) != 0u;
}

ReservoirBuild reservoirStart() {
    return ReservoirBuild(directLightNone(), 0.0, 0.0, 0.0);
}

void reservoirOffer(inout ReservoirBuild build, uvec4 light, float target, float weight, float count, float pick) {
    build.count += count;
    if (weight <= 0.0) {
        return;
    }
    build.sum += weight;
    if (pick * build.sum < weight) {
        build.light  = light;
        build.chosen = target;
    }
}

float reservoirWeight(ReservoirBuild build, float support) {
    return build.chosen > 0.0 && support > 0.0 ? build.sum / (support * build.chosen) : 0.0;
}

Reservoir reservoirOver(ReservoirBuild build, float support, float marked, vec3 normal) {
    float weight = reservoirWeight(build, support);
    uvec4 light  = weight > 0.0 ? build.light : directLightNone();
    return Reservoir(light, vec4(weight, build.count, marked, uintBitsToFloat(packSnorm4x8(vec4(normal, 0.0)))));
}

Reservoir reservoirOf(ReservoirBuild build, float marked, vec3 normal) {
    return reservoirOver(build, build.count, marked, normal);
}

Reservoir reservoirEmpty(float marked, vec3 normal) {
    return reservoirOf(reservoirStart(), marked, normal);
}

float reservoirMarked(Reservoir reservoir) {
    return reservoir.state.z;
}

vec3 reservoirNormal(Reservoir reservoir) {
    return unpackSnorm4x8(floatBitsToUint(reservoir.state.w)).xyz;
}
