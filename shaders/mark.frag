#version 450

layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec3 fragColor;
layout(location = 2, component = 3) in float fragGlow;
layout(location = 4) in vec4 fragClipNow;
layout(location = 5) in vec4 fragClipBefore;
layout(location = 7) flat in uint fragConvexMask;
layout(location = 8) flat in vec4 fragInstanceLight;
layout(location = 9) centroid in vec3 fragGridPos;

#include "frame_uniform.glsl"

#define OCCUPANCY_SET 3
#include "occupancy.glsl"
#include "gbuffer.glsl"
#include "motion.glsl"

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outShading;
layout(location = 3) out vec2 outMotion;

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
    surface.openSky   = false;
    surface.rayFlags  = RAY_OFF_GRID;
    surface.occlusion = 0.0;
    surface.exposure  = 0.0;
    surface.glow      = 1.0;
    surface.material  = 0u;

    GTexels texels = encodeSurface(surface);
    outAlbedo      = texels.albedo;
    outNormal      = texels.normal;
    outShading     = texels.shading;
    outMotion      = motionOf(fragClipNow, fragClipBefore);
}
