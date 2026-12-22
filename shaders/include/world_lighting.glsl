#include "light_field.glsl"

const float SUN_TERMINATOR = 0.2;

float sunTerminator(vec3 normal) {
    return smoothstep(0.0, SUN_TERMINATOR, dot(normalize(-ubo.directional_light.direction), normal));
}

vec3 calculateDirectionalLight(vec3 normal) {
    vec3 lightDir = normalize(-ubo.directional_light.direction);

    float wrap = ubo.directional_light.wrap;
    float diff = max((dot(lightDir, normal) + wrap) / (1.0 + wrap), 0.0);

    return diff * ubo.directional_light.color * ubo.directional_light.intensity;
}

vec3 calculateHemisphereAmbient(vec3 normal) {
    return mix(ubo.ambient_ground.rgb, ubo.ambient_sky.rgb, normal.y * 0.5 + 0.5);
}
