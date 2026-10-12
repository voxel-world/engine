#version 460 core

layout(location = 0) in vec3 fragColor;
layout(location = 0, component = 3) in float fragGlow;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) flat in vec4 fragCell;

layout(location = 0) out vec4 outColor;

const vec3 KEY_LIGHT   = vec3(0.4082, 0.8165, 0.4082);
const float SHADE_DARK = 0.42;

void main() {
    if (any(lessThan(gl_FragCoord.xy, fragCell.xy)) ||
        any(greaterThanEqual(gl_FragCoord.xy, fragCell.zw))) {
        discard;
    }

    float towards = (dot(normalize(fragNormal), KEY_LIGHT) * 0.5) + 0.5;
    float shade   = mix(SHADE_DARK, 1.0, towards);

    outColor = vec4(mix(fragColor * shade, fragColor, fragGlow), 1.0);
}
