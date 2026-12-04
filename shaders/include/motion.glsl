#ifndef MOTION_GLSL
#define MOTION_GLSL

vec2 motionOf(vec4 now, vec4 before) {
    return ((now.xy / now.w) - (before.xy / before.w)) * 0.5;
}

#endif
