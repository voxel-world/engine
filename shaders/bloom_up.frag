#version 450

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform PostPush {
    vec4 params;
} push;

layout(location = 0) in vec2 fragUV;

layout(location = 0) out vec4 outColor;

vec3 tapAt(vec2 offset) {
    return texture(source, fragUV + (offset * push.params.xy)).rgb;
}

void main() {
    vec3 sum = tapAt(vec2(0.0, 0.0)) * 4.0;
    sum += (tapAt(vec2(-1.0, 0.0)) + tapAt(vec2(1.0, 0.0)) + tapAt(vec2(0.0, -1.0)) +
            tapAt(vec2(0.0, 1.0))) *
           2.0;
    sum += tapAt(vec2(-1.0, -1.0)) + tapAt(vec2(1.0, -1.0)) + tapAt(vec2(-1.0, 1.0)) +
           tapAt(vec2(1.0, 1.0));

    outColor = vec4(sum / 16.0, 1.0);
}
