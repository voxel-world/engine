const vec3 DIRECT_LUMA         = vec3(0.2126, 0.7152, 0.0722);
const float DIRECT_FACE_SPREAD = 0.45;

vec3 directFacing(uint facing) {
    return emitterFacing(facing);
}

bool directKnown(ivec3 voxel) {
    return occupancyKnows(voxel >> OCCUPANCY_CHUNK_SHIFT, 0);
}

bool directSolid(ivec3 voxel) {
    return ((occupancyBrickAt(voxel, 0) >> occupancyBrickBit(voxel)) & 1u) != 0u;
}

bool directLightAlive(uvec4 light) {
    if (directLightIsNone(light)) {
        return false;
    }
    if (directLightIsDynamic(light)) {
        return light.x < ubo.point_lights_count;
    }
    ivec3 cell  = ivec3(light.xyz);
    ivec3 ahead = cell + ivec3(directFacing(light.w & 7u));
    if (!directKnown(cell) || !directKnown(ahead)) {
        return true;
    }
    return directSolid(cell) && !directSolid(ahead);
}

vec3 directLightAt(uvec4 light, vec3 point, vec3 normal) {
    if (directLightIsNone(light)) {
        return vec3(0.0);
    }
    if (directLightIsDynamic(light)) {
        if (light.x >= ubo.point_lights_count) {
            return vec3(0.0);
        }
        LightSource source = lightSources.items[light.x];
        float geometry     = lightSourceAt(source, point, normal);
        return geometry > 0.0 ? source.radiance * (geometry / max(source.power, 1.0e-6)) : vec3(0.0);
    }

    ivec3 cell  = ivec3(light.xyz);
    ivec3 chunk = cell >> 6;
    EmitterFace face;
    face.cell   = cell - (chunk * LIGHT_TREE_CHUNK);
    face.facing = light.w & 7u;
    face.level  = (light.w >> 3u) & 255u;
    float level = emitterFaceLight(face, chunk, lightReceiverAt(point, normal), LIGHT_TREE_FALLOFF);
    return ubo.lamp_params.rgb * level;
}

float directTarget(uvec4 light, vec3 point, vec3 normal) {
    return dot(directLightAt(light, point, normal), DIRECT_LUMA);
}

vec3 directLightPoint(uvec4 light, vec2 xi) {
    if (directLightIsDynamic(light)) {
        return lightSourceCentre(lightSources.items[light.x]);
    }
    vec3 facing = directFacing(light.w & 7u);
    vec3 across = abs(facing.x) > 0.5 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 along  = cross(facing, across);
    vec2 spread = (xi - 0.5) * (2.0 * DIRECT_FACE_SPREAD);
    return vec3(ivec3(light.xyz)) + 0.5 + (facing * 0.5) + (across * spread.x) + (along * spread.y);
}

uvec4 directLightOfCandidate(LightCandidate candidate, ivec3 anchor) {
    if (candidateIsDynamic(candidate)) {
        return directLightDynamic(candidate.where);
    }
    return directLightFace(
        candidateCell(candidate, anchor), candidateFacing(candidate), candidateLevel(candidate)
    );
}
