#version 460 core

struct Quad {
    uint data0;
    uint data1;
};

layout(set = 0, binding = 0, std430) readonly buffer Quads {
    Quad quads[];
};

struct Piece {
    mat4 placement;
    mat4 facing;
    vec4 cell;
};

layout(set = 0, binding = 1, std430) readonly buffer Pieces {
    Piece pieces[];
};

layout(set = 0, binding = 2, std430) readonly buffer Palette {
    vec4 palette[];
};

layout(set = 0, binding = 3, std430) readonly buffer Materials {
    vec4 materials[];
};

layout(push_constant) uniform ShowcasePush {
    vec2 inverse_extent;
} push;

layout(location = 0) out vec3 fragColor;
layout(location = 0, component = 3) out float fragGlow;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) flat out vec4 fragCell;

const vec3 NORMALS[6] = vec3[6](
    vec3( 1,  0,  0),
    vec3(-1,  0,  0),
    vec3( 0,  1,  0),
    vec3( 0, -1,  0),
    vec3( 0,  0,  1),
    vec3( 0,  0, -1)
);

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

void main() {
    Quad q = quads[uint(gl_VertexIndex) / 4u];
    uint corner_id = uint(gl_VertexIndex) % 4u;

    uvec3 mn = uvec3(q.data0 & 0x7Fu, (q.data0 >> 7) & 0x7Fu, (q.data0 >> 14) & 0x7Fu);
    uint normal_id   = (q.data0 >> 21) & 0x7u;
    uint palette_idx = (q.data1 >> 14) & 0xFFu;
    uvec3 mx = unpackMax(q.data1, mn, normal_id);

    Piece piece = pieces[gl_InstanceIndex];
    vec3 localPos = vec3(mix(mn, mx, bvec3(FACE_VERTS[normal_id][corner_id])));
    vec4 shown = piece.placement * vec4(localPos, 1.0);

    fragColor  = palette[palette_idx].rgb;
    fragGlow   = materials[q.data0 >> 24].x > 0.0 ? 1.0 : 0.0;
    fragNormal = mat3(piece.facing) * NORMALS[normal_id];
    fragCell   = piece.cell;

    gl_Position = vec4((shown.xy * push.inverse_extent * 2.0) - 1.0, shown.z, 1.0);
}
