const float GBUFFER_NORMAL_STEPS = 1023.0;
const float GBUFFER_NORMAL_ZERO  = 512.0;
const float GBUFFER_NORMAL_REACH = 511.0;
const float GBUFFER_BYTE         = 255.0;
const float GBUFFER_RAY_STEPS    = 3.0;

const uint GBUFFER_STATE_MASK = 63u;
const uint GBUFFER_OPEN_SKY   = 1u << 6u;

bool openSkyOf(float stored) {
    return (uint(round(stored * GBUFFER_NORMAL_STEPS)) & GBUFFER_OPEN_SKY) != 0u;
}

const uint RAY_SWAYS    = 1u;
const uint RAY_OFF_GRID = 2u;

vec2 octahedronWrap(vec2 v) {
    return (1.0 - abs(v.yx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(v, vec2(0.0)));
}

vec2 encodeNormal(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 folded = n.z >= 0.0 ? n.xy : octahedronWrap(n.xy);
    return ((folded * GBUFFER_NORMAL_REACH) + GBUFFER_NORMAL_ZERO) / GBUFFER_NORMAL_STEPS;
}

vec3 decodeNormal(vec2 stored) {
    vec2 folded = ((stored * GBUFFER_NORMAL_STEPS) - GBUFFER_NORMAL_ZERO) / GBUFFER_NORMAL_REACH;
    vec3 n      = vec3(folded, 1.0 - abs(folded.x) - abs(folded.y));
    float t     = clamp(-n.z, 0.0, 1.0);
    n.xy += mix(vec2(t), vec2(-t), greaterThanEqual(n.xy, vec2(0.0)));
    return normalize(n);
}

struct GSurface {
    vec3 albedo;
    float flash;
    vec3 normal;
    uint state;
    bool openSky;
    uint rayFlags;
    float occlusion;
    float exposure;
    float glow;
    uint material;
};

struct GTexels {
    vec4 albedo;
    vec4 normal;
    vec4 shading;
};

GTexels encodeSurface(GSurface s) {
    GTexels t;
    t.albedo  = vec4(s.albedo, s.flash);
    uint code = s.state | (s.openSky ? GBUFFER_OPEN_SKY : 0u);
    t.normal  = vec4(
        encodeNormal(s.normal), float(code) / GBUFFER_NORMAL_STEPS,
        float(s.rayFlags) / GBUFFER_RAY_STEPS
    );
    t.shading = vec4(s.occlusion, s.exposure, s.glow, float(s.material) / GBUFFER_BYTE);
    return t;
}

GSurface decodeSurface(GTexels t) {
    GSurface s;
    s.albedo    = t.albedo.rgb;
    s.flash     = t.albedo.a;
    s.normal    = decodeNormal(t.normal.xy);
    s.state     = uint(round(t.normal.z * GBUFFER_NORMAL_STEPS)) & GBUFFER_STATE_MASK;
    s.openSky   = openSkyOf(t.normal.z);
    s.rayFlags  = uint(round(t.normal.w * GBUFFER_RAY_STEPS));
    s.occlusion = t.shading.r;
    s.exposure  = t.shading.g;
    s.glow      = t.shading.b;
    s.material  = uint(round(t.shading.a * GBUFFER_BYTE));
    return s;
}

vec3 eyeOffsetOf(ivec2 pixel, float depth, uvec2 extent) {
    vec2 centre = vec2(pixel) + 0.5;
    vec2 ndc    = ((centre / vec2(extent)) * 2.0 - 1.0) - ubo.jitter.xy;
    vec4 inView = ubo.inverse_projection * vec4(ndc, depth, 1.0);
    return inView.xyz / inView.w;
}
