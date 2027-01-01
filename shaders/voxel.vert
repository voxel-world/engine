#version 460 core

layout(location = 2) in uint inInstanceIndex;

#include "frame_uniform.glsl"

layout(set = 1, binding = 0, std430) readonly buffer ModelMatrices {
    mat4 models[];
} modelMatrices;

layout(set = 1, binding = 1, std430) readonly buffer NormalMatrices {
    mat4 normals[];
} normalMatrices;

struct Quad {
    uint data0;
    uint data1;
};

layout(set = 1, binding = 2, std430) readonly buffer Quads {
    Quad quads[];
};

layout(set = 1, binding = 3, std430) readonly buffer PreviousModels {
    mat4 previousModels[];
};

struct PaletteEntry {
    vec4 color;
};

layout(set = 2, binding = 0, std430) readonly buffer PaletteBuffer {
    PaletteEntry palette[];
};

struct MaterialEntry {
    vec4 look;
};

layout(set = 2, binding = 1, std430) readonly buffer MaterialBuffer {
    MaterialEntry materials[];
};

layout(push_constant) uniform WorldPush {
    vec4 wind;
    vec4 grid;
    vec4 previous_wind;
} world;

layout(location = 1) out vec3 fragNormal;
layout(location = 2) out vec3 fragColor;
layout(location = 2, component = 3) out float fragGlow;
layout(location = 4) out vec4 fragClipNow;
layout(location = 5) out vec4 fragClipBefore;
layout(location = 7) flat out uint fragConvexMask;
layout(location = 8) flat out vec4 fragInstanceLight;
layout(location = 9) centroid out vec3 fragGridPos;

const vec3 NORMALS[6] = vec3[6](
    vec3( 1,  0,  0),
    vec3(-1,  0,  0),
    vec3( 0,  1,  0),
    vec3( 0, -1,  0),
    vec3( 0,  0,  1),
    vec3( 0,  0, -1)
);

const uint FLAT_ONLY  = 1u << 8u;
const uint FACE_SHIFT = 9u;
const uint STATE_SHIFT = 12u;
const uint MATERIAL_SHIFT = 18u;

const uint TANGENT_U_AXIS[6] = uint[6](2u, 2u, 0u, 0u, 0u, 0u);
const uint TANGENT_V_AXIS[6] = uint[6](1u, 1u, 2u, 2u, 1u, 1u);

uvec3 unpackMax(uint data1, uvec3 mn, uint normal_id) {
    uvec3 mx = mn;
    mx[normal_id >> 1u] += 1u;
    mx[TANGENT_U_AXIS[normal_id]] += (data1 & 0x7Fu) + 1u;
    mx[TANGENT_V_AXIS[normal_id]] += ((data1 >> 7u) & 0x7Fu) + 1u;
    return mx;
}

const uvec3 FACE_VERTS[6][4] = uvec3[6][4](
    uvec3[4](uvec3(1, 0, 0), uvec3(1, 0, 1), uvec3(1, 1, 1), uvec3(1, 1, 0)),
    uvec3[4](uvec3(0, 0, 0), uvec3(0, 1, 0), uvec3(0, 1, 1), uvec3(0, 0, 1)),
    uvec3[4](uvec3(0, 1, 0), uvec3(1, 1, 0), uvec3(1, 1, 1), uvec3(0, 1, 1)),
    uvec3[4](uvec3(0, 0, 0), uvec3(0, 0, 1), uvec3(1, 0, 1), uvec3(1, 0, 0)),
    uvec3[4](uvec3(0, 0, 1), uvec3(0, 1, 1), uvec3(1, 1, 1), uvec3(1, 0, 1)),
    uvec3[4](uvec3(1, 0, 0), uvec3(1, 1, 0), uvec3(0, 1, 0), uvec3(0, 0, 0))
);

const uint SWAY_FLAG = 1u << 22u;
const float FLASH_FULL = 256.0 / 255.0;

#include "leaf_sway.glsl"

void main() {
    Quad q = quads[uint(gl_VertexIndex) / 4u];
    uint corner_id = uint(gl_VertexIndex) % 4u;

    uvec3 mn = uvec3(q.data0 & 0x7Fu, (q.data0 >> 7) & 0x7Fu, (q.data0 >> 14) & 0x7Fu);

    uint normal_id      = (q.data0 >> 21) & 0x7u;
    uint palette_idx    = (q.data1 >> 14) & 0xFFu;
    bool sways          = (q.data1 & SWAY_FLAG) != 0u;

    uvec3 mx = unpackMax(q.data1, mn, normal_id);

    uvec3 pick = FACE_VERTS[normal_id][corner_id];

    mat4 model = modelMatrices.models[inInstanceIndex];

    vec3 localPos = vec3(mix(mn, mx, bvec3(pick)));
    vec4 worldPos = model * vec4(localPos, 1.0);

    mat4 previousModel = previousModels[inInstanceIndex];
    vec4 worldBefore   = previousModel * vec4(localPos, 1.0);

    mat4 normalMatrix = normalMatrices.normals[inInstanceIndex];
    fragGridPos = normalMatrix[3].z > 0.5 ? localPos
                                          : (worldPos.xyz - world.grid.xyz) * world.grid.w;
    if (sways) {
        vec3 outward = (mix(vec3(-1.0), vec3(1.0), bvec3(pick)) * (1.0 - abs(NORMALS[normal_id]))) *
                       ((distance(worldPos.xyz, ubo.viewPos) * SWAY_OVERLAP + SWAY_OVERLAP_LEAST) /
                        length(model[0].xyz));
        worldPos.xyz += leafSway(localPos, model, world.wind) + (mat3(model) * outward);
        worldBefore.xyz += leafSway(localPos, previousModel, world.previous_wind) + (mat3(previousModel) * outward);
    }

    fragNormal = normalize(mat3(normalMatrix) * NORMALS[normal_id]);
    fragInstanceLight = normalMatrix[3];

    float flash = normalMatrix[3].x;
    fragColor = mix(
        palette[palette_idx].color.rgb, palette[uint(floor(flash))].color.rgb,
        fract(flash) * FLASH_FULL
    );
    vec4 material = materials[q.data0 >> 24].look;
    fragGlow  = material.x;

    fragConvexMask = (sways ? FLAT_ONLY : 0u) | (normal_id << FACE_SHIFT) |
                     ((q.data1 >> 26) << STATE_SHIFT) | ((q.data0 >> 24) << MATERIAL_SHIFT);

    fragClipNow    = ubo.proj * ubo.view * worldPos;
    fragClipBefore = ubo.previous_view_projection * worldBefore;
    gl_Position    = normalMatrix[3].y > 0.5 && material.y > 0.5
                         ? vec4(0.0, 0.0, -1.0, 1.0) : fragClipNow;
    gl_Position.xy += ubo.jitter.xy * gl_Position.w;
}
