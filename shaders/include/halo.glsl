const float HALO_NARROWEST   = 4.0;
const float HALO_LEVELS      = 5.0;
const float HALO_MODEL_SHARE = 0.25;
const float HALO_REACH       = 0.5;
const float HALO_WIDENING    = 1.4;
const float HALO_EDGE        = 2.0;
const float HALO_DIMMEST     = 0.35;
const float HALO_FACE        = 1.2;

float haloStrongest(vec3 color) {
    return max(color.r, max(color.g, color.b));
}

vec3 haloFace(vec3 color) {
    float peak = haloStrongest(color);
    vec3 tint  = peak > 0.0 ? color / peak : vec3(1.0);
    return tint * (mix(HALO_DIMMEST, 1.0, min(peak, 1.0)) * HALO_FACE);
}

float haloShown(float share, float screenHeight) {
    return clamp(share * screenHeight / HALO_NARROWEST, 0.0, 1.0);
}

float haloDepth(float share, float screenHeight) {
    float wide = log2(max(share * screenHeight * HALO_REACH / HALO_NARROWEST, 1.0));
    return min(1.0 + wide, HALO_LEVELS);
}

vec3 haloBeside(vec4 spread) {
    float peak = haloStrongest(spread.rgb);
    if (peak <= 0.0) {
        return vec3(0.0);
    }
    float depth  = spread.a / peak;
    float weight = 0.0;
    float each   = 1.0;
    for (float level = 0.0; level < HALO_LEVELS; level += 1.0) {
        weight += each * clamp(depth - level, 0.0, 1.0);
        each   *= HALO_WIDENING;
    }
    return spread.rgb * (HALO_EDGE / max(weight, 1.0));
}
