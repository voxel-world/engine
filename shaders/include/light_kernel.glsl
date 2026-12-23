#ifndef LIGHT_KERNEL_GLSL
#define LIGHT_KERNEL_GLSL

vec4 lightKernel(float blend) {
    float before = 0.25 * (1.0 - blend) * (1.0 - blend);
    float after  = 0.25 * blend * blend;
    return vec4(before, 0.5 - after, 0.5 - before, after);
}

vec3 tentShares(float at) {
    float below = 0.5 * (1.0 - at) * (1.0 - at);
    float above = 0.5 * at * at;
    return vec3(below, 1.0 - below - above, above);
}

#endif
