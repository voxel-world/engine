#version 450

#include "glow.glsl"

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform PostPush {
    vec4 params;
} push;

layout(location = 0) in vec2 fragUV;

layout(location = 0) out vec4 outColor;

const float GLOW_FINITE = 1.0e30;

vec4 glowOf(vec4 texel) {
    float peak = glowStrongest(texel.rgb);
    if (texel.a <= 0.0 || !(peak < GLOW_FINITE)) {
        return vec4(0.0);
    }
    float height = float(textureSize(source, 0).y);
    return vec4(texel.rgb, peak * glowDepth(texel.a, height)) * glowShown(texel.a, height);
}

vec4 glowAt(vec2 offset) {
    vec4 texel = texture(source, fragUV + (offset * push.params.xy));
    return push.params.z < 0.5 ? glowOf(texel) : texel;
}

void main() {
    vec4 a = glowAt(vec2(-2.0, 2.0));
    vec4 b = glowAt(vec2(0.0, 2.0));
    vec4 c = glowAt(vec2(2.0, 2.0));
    vec4 d = glowAt(vec2(-1.0, 1.0));
    vec4 e = glowAt(vec2(1.0, 1.0));
    vec4 f = glowAt(vec2(-2.0, 0.0));
    vec4 g = glowAt(vec2(0.0, 0.0));
    vec4 h = glowAt(vec2(2.0, 0.0));
    vec4 i = glowAt(vec2(-1.0, -1.0));
    vec4 j = glowAt(vec2(1.0, -1.0));
    vec4 k = glowAt(vec2(-2.0, -2.0));
    vec4 l = glowAt(vec2(0.0, -2.0));
    vec4 m = glowAt(vec2(2.0, -2.0));

    vec4 sum = ((d + e + i + j) * 0.125) + (g * 0.125) + ((b + f + h + l) * 0.0625) +
               ((a + c + k + m) * 0.03125);

    float held = glowStrongest(sum.rgb);
    float left = push.params.z < 0.5 || held <= 0.0 ? 1.0 : clamp((sum.a / held) - push.params.z, 0.0, 1.0);
    outColor   = sum * left;
}
