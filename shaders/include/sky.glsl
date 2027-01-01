const uint DIRECTIONAL_SKY = 1u << 1u;
const float SKY_HALF_CELLS = 192.0;

bool showsSky() {
    return (push.extent.z & DIRECTIONAL_SKY) != 0u;
}

vec3 skyDirection(ivec2 pixel) {
    vec2 ndc = (vec2(pixel) + 0.5) * (2.0 / vec2(push.extent.xy)) - 1.0 - ubo.jitter.xy;
    vec2 span = vec2(ubo.inverse_projection[0][0], ubo.inverse_projection[1][1]);
    return normalize(mat3(ubo.inverse_view) * vec3(ndc * span, -1.0));
}

vec3 horizonColor(vec3 ray) {
    float facing = max(dot(ray.xz, push.sun.xz), 0.0);
    float broad = facing * facing;
    broad *= broad;
    float core = broad * broad;
    core *= core;
    float height = max(ray.y, 0.0);
    vec3 warmth = mix(push.band.rgb, push.glow.rgb, core * (1.0 - smoothstep(0.0, 0.24, height)));
    vec3 horizon = mix(push.sky.rgb, warmth, broad);
    float low = 1.0 - height;
    low *= low;
    vec3 sky = mix(push.zenith.rgb, horizon, low * low);
    float sun = smoothstep(0.96, 1.0, dot(ray, push.sun.xyz));
    float moon = smoothstep(0.98, 1.0, dot(ray, push.moon.xyz));
    return sky + vec3(0.65, 0.34, 0.08) * (sun * sun * push.glow.w)
               + vec3(0.04, 0.06, 0.12) * (moon * moon * push.moon.w);
}

vec3 starlight(vec3 ray) {
    vec3 axis = abs(ray);
    float major = max(axis.x, max(axis.y, axis.z));
    vec3 cube = clamp(ray * (SKY_HALF_CELLS / major), 0.5 - SKY_HALF_CELLS, SKY_HALF_CELLS - 0.5);
    ivec3 cell = ivec3(floor(cube));
    uint hash = uint(cell.x) * 0x8da6b343u ^ uint(cell.y) * 0xd8163841u ^ uint(cell.z) * 0xcb1ab31fu;
    hash ^= hash >> 16;
    hash *= 0x7feb352du;
    hash ^= hash >> 15;
    vec3 centre = (vec3(cell) + 0.5) / SKY_HALF_CELLS;
    float projected = inversesqrt(dot(centre, centre));
    float chance = 0.0035 * projected * projected * projected;
    if (float(hash & 65535u) >= chance * 65536.0) {
        return vec3(0.0);
    }
    float strength = float(hash >> 16) / 65535.0;
    float light = (0.12 + 0.95 * strength * strength) * push.sun.w * smoothstep(0.015, 0.25, ray.y);
    return vec3(0.80, 0.89, 1.0) * light;
}

vec2 bodyOffset(vec3 ray, vec3 centre) {
    vec3 right = dot(centre.xz, centre.xz) > 1e-8
        ? normalize(vec3(centre.z, 0.0, -centre.x)) : vec3(1.0, 0.0, 0.0);
    vec3 up = cross(centre, right);
    return vec2(dot(ray, right), dot(ray, up)) * SKY_HALF_CELLS;
}

vec3 moonColor(vec2 offset) {
    vec2 cell = floor(offset) + 0.5;
    bool shadow = cell.x < -5.0 || cell.y < -5.0;
    bool crater = all(lessThan(abs(cell - vec2(-3.0, 2.0)), vec2(2.0, 1.5))) ||
                  all(lessThan(abs(cell - vec2(2.0, -2.0)), vec2(1.0, 2.0))) ||
                  all(lessThan(abs(cell - vec2(4.0, 4.0)), vec2(1.0)));
    return vec3(1.35, 1.72, 2.25) * (crater ? 0.42 : (shadow ? 0.66 : 1.0));
}

vec3 skyColor(vec3 ray) {
    vec3 sky = horizonColor(ray);
    if (ray.y <= -0.035) {
        return sky;
    }
    if (push.sun.w > 0.0) {
        sky += starlight(ray);
    }
    float visible = smoothstep(-0.035, 0.015, ray.y);
    if (dot(ray, push.sun.xyz) > 0.997) {
        vec2 offset = abs(bodyOffset(ray, push.sun.xyz));
        if (max(offset.x, offset.y) < 10.0) {
            vec3 sun = mix(vec3(4.0, 2.0, 0.42), vec3(4.0, 3.8, 3.0), smoothstep(-0.02, 0.24, push.sun.y));
            return mix(sky, sun, visible);
        }
    }
    if (dot(ray, push.moon.xyz) > 0.998) {
        vec2 offset = bodyOffset(ray, push.moon.xyz);
        if (max(abs(offset.x), abs(offset.y)) < 7.0) {
            return mix(sky, moonColor(offset), visible);
        }
    }
    return sky;
}
