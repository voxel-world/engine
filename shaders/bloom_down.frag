#version 450

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform PostPush {
    vec4 params;
} push;

layout(location = 0) in vec2 fragUV;

layout(location = 0) out vec4 outColor;

const float GLOW_CEILING = 64.0;
const float GLOW_FINITE  = 1.0e30;

vec3 glowOf(vec2 uv) {
    vec4 texel = texture(source, uv);
    if (push.params.z < 0.5) {
        return texel.rgb;
    }

    vec3 glow = texel.rgb * texel.a;
    if (!(abs(glow.x + glow.y + glow.z) < GLOW_FINITE)) {
        return vec3(0.0);
    }
    return clamp(glow, 0.0, GLOW_CEILING);
}

const vec3 BLOOM_LUMA = vec3(0.2126, 0.7152, 0.0722);

vec3 glowAt(vec2 offset) {
    return glowOf(fragUV + (offset * push.params.xy));
}

float tamed(vec3 group) {
    return push.params.z < 0.5 ? 1.0 : 1.0 / (1.0 + dot(group, BLOOM_LUMA));
}

void main() {
    vec3 a = glowAt(vec2(-2.0, 2.0));
    vec3 b = glowAt(vec2(0.0, 2.0));
    vec3 c = glowAt(vec2(2.0, 2.0));
    vec3 d = glowAt(vec2(-1.0, 1.0));
    vec3 e = glowAt(vec2(1.0, 1.0));
    vec3 f = glowAt(vec2(-2.0, 0.0));
    vec3 g = glowAt(vec2(0.0, 0.0));
    vec3 h = glowAt(vec2(2.0, 0.0));
    vec3 i = glowAt(vec2(-1.0, -1.0));
    vec3 j = glowAt(vec2(1.0, -1.0));
    vec3 k = glowAt(vec2(-2.0, -2.0));
    vec3 l = glowAt(vec2(0.0, -2.0));
    vec3 m = glowAt(vec2(2.0, -2.0));

    vec3 inner     = (d + e + i + j) * 0.25;
    vec3 upLeft    = (a + b + f + g) * 0.25;
    vec3 upRight   = (b + c + g + h) * 0.25;
    vec3 downLeft  = (f + g + k + l) * 0.25;
    vec3 downRight = (g + h + l + m) * 0.25;

    float wInner     = 0.5 * tamed(inner);
    float wUpLeft    = 0.125 * tamed(upLeft);
    float wUpRight   = 0.125 * tamed(upRight);
    float wDownLeft  = 0.125 * tamed(downLeft);
    float wDownRight = 0.125 * tamed(downRight);

    vec3 sum = (inner * wInner) + (upLeft * wUpLeft) + (upRight * wUpRight) +
               (downLeft * wDownLeft) + (downRight * wDownRight);
    float weight = wInner + wUpLeft + wUpRight + wDownLeft + wDownRight;

    outColor = vec4(sum / max(weight, 1.0e-6), 1.0);
}
