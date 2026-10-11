#version 450

layout(location = 0) in vec2 inPixel;
layout(location = 1) in vec2 inUV;
layout(location = 2) in uint inTint;

layout(push_constant) uniform SpritePush {
    vec2 inverse_extent;
} push;

layout(location = 0) out vec2 fragUV;
layout(location = 1) out vec4 fragTint;

vec3 linearFromDisplay(vec3 shown) {
    vec3 low  = shown / 12.92;
    vec3 high = pow((shown + 0.055) / 1.055, vec3(2.4));
    return mix(low, high, step(vec3(0.04045), shown));
}

void main() {
    vec4 tint = vec4(
        float((inTint >> 24) & uint(0xFF)), float((inTint >> 16) & uint(0xFF)),
        float((inTint >> 8) & uint(0xFF)), float(inTint & uint(0xFF))
    ) / 255.0;

    fragUV      = inUV;
    fragTint    = vec4(linearFromDisplay(tint.rgb), tint.a);
    gl_Position = vec4((inPixel * push.inverse_extent * 2.0) - 1.0, 0.0, 1.0);
}
