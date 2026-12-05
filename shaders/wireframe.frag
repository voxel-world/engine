#version 450

layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec3 fragColor;

layout(location = 0) out vec4 outColor;

void main() {
    float facet = 0.6 + (0.4 * abs(normalize(fragNormal).y));
    outColor    = vec4(fragColor * facet, 0.0);
}
