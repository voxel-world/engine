#version 450

layout(set = 0, binding = 0) uniform sampler2D sheet;

layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec4 fragTint;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sheet, fragUV) * fragTint;
}
