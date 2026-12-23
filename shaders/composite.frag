#version 450

#include "tonemap.glsl"
#include "halo.glsl"

layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 0) uniform sampler2D bloom;

layout(push_constant) uniform PostPush {
    vec4 params;
} push;

layout(location = 0) in vec2 fragUV;

layout(location = 0) out vec4 outColor;

vec3 heat(float share) {
    const vec3 steps[6] = vec3[6](
        vec3(0.0, 0.0, 0.0), vec3(0.05, 0.1, 0.55), vec3(0.0, 0.65, 0.7), vec3(0.35, 0.8, 0.1),
        vec3(1.0, 0.8, 0.0), vec3(1.0, 0.1, 0.05)
    );

    float at = clamp(share, 0.0, 1.0) * 5.0;
    int low  = min(int(at), 4);
    return mix(steps[low], steps[low + 1], at - float(low));
}

const float DISPLAY_STEP = 1.0 / 255.0;

float hashOf(uvec2 at, uint salt) {
    uint state = (at.x * 1973u) ^ (at.y * 9277u) ^ (salt * 26699u);
    state      = (state ^ 61u) ^ (state >> 16u);
    state     *= 9u;
    state      = state ^ (state >> 4u);
    state     *= 0x27d4eb2du;
    state      = state ^ (state >> 15u);
    return float(state) * (1.0 / 4294967296.0);
}

vec3 encodedFromLinear(vec3 linear) {
    vec3 low  = linear * 12.92;
    vec3 high = (1.055 * pow(linear, vec3(1.0 / 2.4))) - 0.055;
    return mix(high, low, lessThanEqual(linear, vec3(0.0031308)));
}

vec3 linearFromEncoded(vec3 encoded) {
    vec3 low  = encoded / 12.92;
    vec3 high = pow((encoded + 0.055) / 1.055, vec3(2.4));
    return mix(high, low, lessThanEqual(encoded, vec3(0.04045)));
}

vec3 dithered(vec3 display) {
    uvec2 at    = uvec2(gl_FragCoord.xy);
    float noise = hashOf(at, 1u) - hashOf(at, 2u);
    vec3 encoded = encodedFromLinear(clamp(display, 0.0, 1.0)) + (noise * DISPLAY_STEP);
    return linearFromEncoded(clamp(encoded, 0.0, 1.0));
}

void main() {
    vec4 seen  = texture(scene, fragUV);
    vec3 color = seen.rgb;

    if (push.params.w > 0.0) {
        outColor = vec4(color.r > push.params.w ? vec3(1.0) : heat(color.r / push.params.w), 1.0);
        return;
    }

    if (push.params.z > 0.0) {
        vec3 beside  = haloBeside(texture(bloom, fragUV)) * push.params.z;
        float shines = haloShown(seen.a, float(textureSize(scene, 0).y));
        color        = mix(sqrt((color * color) + (beside * beside)), max(color, beside), shines);
    }

    outColor = vec4(dithered(displayFromScene(color, push.params.xy)), 1.0);
}
