#version 460 core

layout(set = 0, binding = 0) uniform UniformBufferObject {
    mat4 view;
    mat4 proj;
} ubo;

struct Particle {
    vec4 place;
    vec4 look;
};

layout(set = 1, binding = 0, std430) readonly buffer Particles {
    Particle particles[];
};

struct PaletteEntry {
    vec4 color;
};

layout(set = 4, binding = 0, std430) readonly buffer PaletteBuffer {
    PaletteEntry palette[];
};

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out vec3 fragColor;
layout(location = 2, component = 3) out float fragGlow;
layout(location = 3) out float viewDepth;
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

const vec3 FACE_VERTS[6][4] = vec3[6][4](
    vec3[4](vec3(1, 0, 0), vec3(1, 0, 1), vec3(1, 1, 1), vec3(1, 1, 0)),
    vec3[4](vec3(0, 0, 0), vec3(0, 1, 0), vec3(0, 1, 1), vec3(0, 0, 1)),
    vec3[4](vec3(0, 1, 0), vec3(1, 1, 0), vec3(1, 1, 1), vec3(0, 1, 1)),
    vec3[4](vec3(0, 0, 0), vec3(0, 0, 1), vec3(1, 0, 1), vec3(1, 0, 0)),
    vec3[4](vec3(0, 0, 1), vec3(0, 1, 1), vec3(1, 1, 1), vec3(1, 0, 1)),
    vec3[4](vec3(1, 0, 0), vec3(1, 1, 0), vec3(0, 1, 0), vec3(0, 0, 0))
);

const uint CORNER_ORDER[6] = uint[6](0u, 1u, 2u, 2u, 3u, 0u);

const float NO_CORNER_SHADING = -1.0;

// см. docs/architecture/render-frame.md#кадр-и-вывод-изображения
void main() {
    uint face   = uint(gl_VertexIndex) / 6u;
    uint corner = CORNER_ORDER[uint(gl_VertexIndex) % 6u];

    Particle shown = particles[gl_InstanceIndex];
    vec3 local     = (FACE_VERTS[face][corner] - 0.5) * shown.place.w;
    vec4 worldPos  = vec4(shown.place.xyz + local, 1.0);

    fragPos           = worldPos.xyz;
    fragGridPos       = worldPos.xyz;
    fragNormal        = NORMALS[face];
    fragInstanceLight = vec4(0.0, 0.0, NO_CORNER_SHADING, 0.0);
    fragColor         = palette[uint(shown.look.x)].color.rgb;
    fragGlow          = shown.look.y;
    fragConvexMask    = FLAT_ONLY | (face << FACE_SHIFT);

    viewDepth   = -(ubo.view * worldPos).z;
    gl_Position = ubo.proj * ubo.view * worldPos;
}
