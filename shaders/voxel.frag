#version 460 core

layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec3 fragColor;
layout(location = 2, component = 3) in float fragGlow;
layout(location = 4) in vec4 fragClipNow;
layout(location = 5) in vec4 fragClipBefore;
layout(location = 7) flat in uint fragConvexMask;
layout(location = 8) flat in vec4 fragInstanceLight;
layout(location = 9) centroid in vec3 fragGridPos;

#include "frame_uniform.glsl"
#include "gbuffer.glsl"
#include "motion.glsl"

#define OCCUPANCY_SET 5
#include "occupancy.glsl"

const uint FLAT_ONLY     = 1u << 8u;
const uint FACE_SHIFT    = 9u;
const uint STATE_SHIFT   = 12u;
const uint MATERIAL_SHIFT = 18u;
const vec3 CORNER_REACH = vec3(416.0, 480.0, 416.0);
const vec3 CORNER_FADE  = vec3(32.0, 16.0, 32.0);

float cornerLevel(uint a, uint b, uint diagonal) {
    return (a + b == 2u) ? 3.0 : float(a + b + diagonal);
}

float cornersAcross(uint around, vec2 at) {
    uint minusU = (around >> 3u) & 1u;
    uint plusU  = (around >> 5u) & 1u;
    uint minusV = (around >> 1u) & 1u;
    uint plusV  = (around >> 7u) & 1u;

    float c00 = cornerLevel(minusU, minusV, around & 1u);
    float c10 = cornerLevel(plusU, minusV, (around >> 2u) & 1u);
    float c11 = cornerLevel(plusU, plusV, (around >> 8u) & 1u);
    float c01 = cornerLevel(minusU, plusV, (around >> 6u) & 1u);

    return mix(mix(c00, c10, at.x), mix(c01, c11, at.x), at.y) * (1.0 / 3.0);
}

vec3 tentShares(float at) {
    float below = 0.5 * (1.0 - at) * (1.0 - at);
    float above = 0.5 * at * at;
    return vec3(below, 1.0 - below - above, above);
}

vec3 rowOf(uint around, uint row) {
    uint bits = around >> (row * 3u);
    return vec3(float(bits & 1u), float((bits >> 1u) & 1u), float((bits >> 2u) & 1u));
}

float occludedAcross(uint around, vec2 at) {
    uint hidden = (((around >> 1u) & (around >> 3u)) & 1u) |
                  ((((around >> 1u) & (around >> 5u)) & 1u) << 2u) |
                  ((((around >> 3u) & (around >> 7u)) & 1u) << 6u) |
                  ((((around >> 5u) & (around >> 7u)) & 1u) << 8u);
    uint filled = (around | hidden) & ~0x10u;

    vec3 across = tentShares(at.x);
    vec3 along  = tentShares(at.y);
    return (along.x * dot(across, rowOf(filled, 0u))) + (along.y * dot(across, rowOf(filled, 1u))) +
           (along.z * dot(across, rowOf(filled, 2u)));
}

vec3 cornersFromOccupancy() {
    uint face = (fragConvexMask >> FACE_SHIFT) & 7u;

    int axis = int(face >> 1u);
    int u    = (axis + 1) % 3;
    int v    = (axis + 2) % 3;

    ivec3 outward = ivec3(0);
    outward[axis] = (face & 1u) == 0u ? 1 : -1;

    bool wantsExposure = face == 2u && (fragConvexMask & FLAT_ONLY) == 0u;

    vec2 at = vec2(fract(fragGridPos[u]), fract(fragGridPos[v]));

    if (fragInstanceLight.z > 0.5) {
        ModelVolume volume = modelVolumeOf(fragInstanceLight.zw);

        ivec3 alongU = ivec3(0);
        alongU[u]    = 1;
        ivec3 alongV = ivec3(0);
        alongV[v]    = 1;

        ivec3 within = ivec3(floor(fragGridPos - (0.5 * vec3(outward))));

        float shaded = occludedAcross(modelPatch(volume, within + outward, alongU, alongV, 0u), at);
        float raised = 0.0;
        if (wantsExposure) {
            raised = cornersAcross(~modelPatch(volume, within, alongU, alongV, 1u) & 0x1FFu, at);
        }
        return vec3(shaded, raised, 1.0);
    }

    vec3 fromEye = abs(fragGridPos - ubo.occupancy_eye.xyz);
    vec3 fading  = smoothstep(CORNER_REACH - CORNER_FADE, CORNER_REACH, fromEye);
    float weight = 1.0 - max(fading.x, max(fading.y, fading.z));
    if (weight <= 0.0) {
        return vec3(0.0);
    }
    ivec3 host = (ubo.occupancy_base.xyz << OCCUPANCY_CHUNK_SHIFT) +
                 ivec3(floor(fragGridPos - (0.5 * vec3(outward))));
    if (!occupancyKnows(host >> OCCUPANCY_CHUNK_SHIFT, 0)) {
        return vec3(0.0);
    }

    ivec3 front = host + outward;

    OccupancyBricks ahead = occupancyBricksAround(front, u, v);

    float occlusion = 0.0;
    if ((ahead.packed & occupancyLayerBits(front[axis], axis)) != 0u) {
        occlusion = occludedAcross(occupancyPatch(ahead, front[axis], axis), at);
    }

    float exposure = 0.0;
    if (wantsExposure) {
        OccupancyBricks under = ahead;
        if ((host.y >> 1) != (front.y >> 1)) {
            under = occupancyBricksAround(host, u, v);
        }
        uint ground = occupancyLayerBits(host.y, axis);
        if ((under.packed & ground) != ground) {
            uint open = ~occupancyPatch(under, host.y, axis) & 0x1FFu;
            exposure  = cornersAcross(open, at);
        }
    }

    return vec3(occlusion, exposure, weight);
}

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outShading;
layout(location = 3) out vec2 outMotion;

void main() {
    uint skips  = ubo.shading_skips.x;
    vec3 normal = normalize(fragNormal);

    bool shadesCorners = fragInstanceLight.z > -0.5 && (skips & SKIPS_CORNERS) == 0u;
    vec3 corners       = shadesCorners ? cornersFromOccupancy() : vec3(0.0);

    GSurface surface;
    surface.albedo    = fragColor;
    surface.flash     = fract(fragInstanceLight.x) * (256.0 / 255.0);
    surface.normal    = normal;
    surface.state     = (fragConvexMask >> STATE_SHIFT) & 63u;
    surface.rayFlags  = ((fragConvexMask & FLAT_ONLY) != 0u ? RAY_SWAYS : 0u) |
                       (abs(fragInstanceLight.z) > 0.5 ? RAY_OFF_GRID : 0u);
    surface.occlusion = pow(corners.x * corners.z, ubo.corner_shading.ao_curve);
    surface.exposure  = pow(corners.y * corners.z, ubo.corner_shading.convex_curve);
    surface.glow      = fragGlow;
    surface.material  = (fragConvexMask >> MATERIAL_SHIFT) & 255u;

    GTexels texels = encodeSurface(surface);
    outAlbedo      = texels.albedo;
    outNormal      = texels.normal;
    outShading     = texels.shading;
    outMotion      = motionOf(fragClipNow, fragClipBefore);
}
