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

float bitShare(uint bits, uint bit) {
    return (bits & bit) != 0u ? 1.0 : 0.0;
}

float cornerLevel(float a, float b, float diagonal) {
    return (a + b == 2.0) ? 3.0 : a + b + diagonal;
}

float cornersAcross(uint around, vec2 at) {
    float minusU = bitShare(around, 0x8u);
    float plusU  = bitShare(around, 0x20u);
    float minusV = bitShare(around, 0x2u);
    float plusV  = bitShare(around, 0x80u);

    float c00 = cornerLevel(minusU, minusV, bitShare(around, 0x1u));
    float c10 = cornerLevel(plusU, minusV, bitShare(around, 0x4u));
    float c11 = cornerLevel(plusU, plusV, bitShare(around, 0x100u));
    float c01 = cornerLevel(minusU, plusV, bitShare(around, 0x40u));

    return mix(mix(c00, c10, at.x), mix(c01, c11, at.x), at.y) * (1.0 / 3.0);
}

vec3 tentShares(float at) {
    float below = 0.5 * (1.0 - at) * (1.0 - at);
    float above = 0.5 * at * at;
    return vec3(below, 1.0 - below - above, above);
}

float rowOf(uint around, uint row, vec3 across) {
    uint bits = around >> (row * 3u);
    return ((bits & 1u) != 0u ? across.x : 0.0) + ((bits & 2u) != 0u ? across.y : 0.0) +
           ((bits & 4u) != 0u ? across.z : 0.0);
}

float occludedAcross(uint around, vec2 at) {
    uint hidden = (((around >> 1u) & (around >> 3u)) & 1u) |
                  ((((around >> 1u) & (around >> 5u)) & 1u) << 2u) |
                  ((((around >> 3u) & (around >> 7u)) & 1u) << 6u) |
                  ((((around >> 5u) & (around >> 7u)) & 1u) << 8u);
    uint filled = (around | hidden) & ~0x10u;

    vec3 across = tentShares(at.x);
    vec3 along  = tentShares(at.y);
    return (along.x * rowOf(filled, 0u, across)) + (along.y * rowOf(filled, 1u, across)) +
           (along.z * rowOf(filled, 2u, across));
}

vec3 cornersFromOccupancy() {
    uint face = (fragConvexMask >> FACE_SHIFT) & 7u;

    int axis = int(face >> 1u);

    ivec3 alongU  = faceAcrossOf(axis);
    ivec3 alongV  = faceDownOf(axis);
    ivec3 normalOf = ivec3(1) - alongU - alongV;
    ivec3 outward = (face & 1u) == 0u ? normalOf : -normalOf;

    bool wantsExposure = face == 2u && (fragConvexMask & FLAT_ONLY) == 0u;

    vec2 at = fract(faceSpaceOf(fragGridPos, axis).xy);

    if (fragInstanceLight.z > 0.5) {
        ModelVolume volume = modelVolumeOf(fragInstanceLight.zw);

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

    OccupancyBricks ahead = occupancyBricksAround(front, alongU, alongV);
    int frontLayer        = faceDepthOf(front, axis);

    float occlusion = 0.0;
    if ((ahead.packed & occupancyLayerBits(frontLayer, axis)) != 0u) {
        occlusion = occludedAcross(occupancyPatch(ahead, frontLayer, axis), at);
    }

    float exposure = 0.0;
    if (wantsExposure) {
        OccupancyBricks under = ahead;
        if ((host.y >> 1) != (front.y >> 1)) {
            under = occupancyBricksAround(host, alongU, alongV);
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
