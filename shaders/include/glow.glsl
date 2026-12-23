const float GLOW_NARROWEST   = 4.0;
const float GLOW_LEVELS      = 5.0;
const float GLOW_MODEL_SHARE = 0.25;
const float GLOW_REACH       = 0.5;
const float GLOW_WIDENING    = 1.4;
const float GLOW_EDGE        = 2.0;
const float GLOW_DIMMEST     = 0.35;
const float GLOW_FACE        = 1.2;

float glowStrongest(vec3 color) {
    return max(color.r, max(color.g, color.b));
}

vec3 glowFace(vec3 color) {
    float peak = glowStrongest(color);
    vec3 tint  = peak > 0.0 ? color / peak : vec3(1.0);
    return tint * (mix(GLOW_DIMMEST, 1.0, min(peak, 1.0)) * GLOW_FACE);
}

float glowShown(float share, float screenHeight) {
    return clamp(share * screenHeight / GLOW_NARROWEST, 0.0, 1.0);
}

float glowDepth(float share, float screenHeight) {
    float wide = log2(max(share * screenHeight * GLOW_REACH / GLOW_NARROWEST, 1.0));
    return min(1.0 + wide, GLOW_LEVELS);
}

vec3 glowBeside(vec4 spread) {
    float peak = glowStrongest(spread.rgb);
    if (peak <= 0.0) {
        return vec3(0.0);
    }
    float depth  = spread.a / peak;
    float weight = 0.0;
    float each   = 1.0;
    for (float level = 0.0; level < GLOW_LEVELS; level += 1.0) {
        weight += each * clamp(depth - level, 0.0, 1.0);
        each   *= GLOW_WIDENING;
    }
    return spread.rgb * (GLOW_EDGE / max(weight, 1.0));
}
