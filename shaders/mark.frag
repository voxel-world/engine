#version 450

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec3 fragColor;
layout(location = 2, component = 3) in float fragGlow;
layout(location = 3) in float viewDepth;
layout(location = 7) flat in uint fragConvexMask;
layout(location = 8) flat in vec4 fragInstanceLight;
layout(location = 9) centroid in vec3 fragGridPos;

layout(set = 0, binding = 0) uniform UniformBufferObject {
    mat4 view;
    mat4 proj;
    layout(offset = 432) vec4 occupancy_eye;
    layout(offset = 448) ivec4 occupancy_base;
} ubo;

#define OCCUPANCY_SET 5
#include "occupancy.glsl"
#include "gbuffer.glsl"

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outShading;

const float CLEARANCE = 3.0;
const float REACH     = 420.0;

void main() {
    if (fragInstanceLight.z <= 0.5) {
        vec3 eye   = ubo.occupancy_eye.xyz;
        vec3 to    = fragGridPos - eye;
        float away = length(to);

        OccupancyHit hit = marchOccupancy(
            ubo.occupancy_base.xyz, eye, to / away, min(away - CLEARANCE, REACH), 0
        );
        if (hit.found && hit.level == 0) {
            discard;
        }
    }

    GSurface surface;
    surface.albedo    = vec3(1.0, 0.0, 1.0);
    surface.flash     = 1.0;
    surface.normal    = normalize(fragNormal);
    surface.state     = 0u;
    surface.occlusion = 0.0;
    surface.exposure  = 0.0;
    surface.glow      = 1.0;
    surface.material  = 0u;

    GTexels texels = encodeSurface(surface);
    outAlbedo      = texels.albedo;
    outNormal      = texels.normal;
    outShading     = texels.shading;
}
