#version 450

#include "halo.glsl"

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform PostPush {
    vec4 params;
} push;

layout(location = 0) in vec2 fragUV;

layout(location = 0) out vec4 outColor;

const float HALO_FINITE = 1.0e30;

vec4 haloOf(vec4 texel) {
    float peak = haloStrongest(texel.rgb);
    if (texel.a <= 0.0 || !(peak < HALO_FINITE)) {
        return vec4(0.0);
    }
    float height = float(textureSize(source, 0).y);
    return vec4(texel.rgb, peak * haloDepth(texel.a, height)) * haloShown(texel.a, height);
}

vec4 haloAt(vec2 offset) {
    vec4 texel = texture(source, fragUV + (offset * push.params.xy));
    return push.params.z < 0.5 ? haloOf(texel) : texel;
}

void main() {
    vec4 a = haloAt(vec2(-2.0, 2.0));
    vec4 b = haloAt(vec2(0.0, 2.0));
    vec4 c = haloAt(vec2(2.0, 2.0));
    vec4 d = haloAt(vec2(-1.0, 1.0));
    vec4 e = haloAt(vec2(1.0, 1.0));
    vec4 f = haloAt(vec2(-2.0, 0.0));
    vec4 g = haloAt(vec2(0.0, 0.0));
    vec4 h = haloAt(vec2(2.0, 0.0));
    vec4 i = haloAt(vec2(-1.0, -1.0));
    vec4 j = haloAt(vec2(1.0, -1.0));
    vec4 k = haloAt(vec2(-2.0, -2.0));
    vec4 l = haloAt(vec2(0.0, -2.0));
    vec4 m = haloAt(vec2(2.0, -2.0));

    vec4 sum = ((d + e + i + j) * 0.125) + (g * 0.125) + ((b + f + h + l) * 0.0625) +
               ((a + c + k + m) * 0.03125);

    float held = haloStrongest(sum.rgb);
    float left = push.params.z < 0.5 || held <= 0.0 ? 1.0 : clamp((sum.a / held) - push.params.z, 0.0, 1.0);
    outColor   = sum * left;
}
