const float RAY_SKY_DISTANCE = 65504.0;
const float PLANE_SLACK = 1.5;
const float PLANE_FLOOR = 0.05;

struct RaySurface {
    bool present;
    vec3 voxels;
    vec3 normal;
    float viewDepth;
    uint rayFlags;
};

RaySurface raySurfaceAt(ivec2 pixel) {
    float depth = texelFetch(depthMap, pixel, 0).r;
    if (depth <= 0.0) {
        return RaySurface(false, vec3(0.0), vec3(0.0, 1.0, 0.0), RAY_SKY_DISTANCE, 0u);
    }

    vec4 packed  = texelFetch(normalMap, pixel, 0);
    vec3 eyeTo   = eyeOffsetOf(pixel, depth, push.extent.xy);
    vec3 world   = ubo.viewPos + (mat3(ubo.inverse_view) * eyeTo);
    vec3 normal  = decodeNormal(packed.xy);
    uint flags   = uint(round(packed.w * GBUFFER_RAY_STEPS));
    return RaySurface(true, voxelsFromWorld(world), normal, -eyeTo.z, flags);
}

float markedDepth(RaySurface surface) {
    return (surface.rayFlags & RAY_OFF_GRID) != 0u ? -surface.viewDepth : surface.viewDepth;
}

bool sameKind(float marked, float other) {
    return other != 0.0 && ((marked < 0.0) == (other < 0.0));
}

bool historyHolds(float stored, float marked, float expects, float slack) {
    return sameKind(marked, stored) && abs(abs(stored) - expects) <= (slack * expects);
}

float voxelFootprint(float viewDepth) {
    float span = ubo.proj[3][3] > 0.5 ? 1.0 : viewDepth;
    return span * ubo.light_grid.w * 2.0 / (abs(ubo.proj[1][1]) * float(push.extent.y));
}

struct Plane {
    vec3 eye;
    vec3 normal;
    float slack;
    float marked;
    ivec2 pixel;
    vec3 across;
    float lift;
    float facing;
};

Plane planeOf(ivec2 pixel, float marked, vec3 worldNormal) {
    float viewDepth = abs(marked);
    float footprint = voxelFootprint(viewDepth);
    float slack     = ((footprint * PLANE_SLACK) + PLANE_FLOOR) / ubo.light_grid.w;
    vec3 normal     = mat3(ubo.view) * worldNormal;

    vec2 ndc   = (((vec2(pixel) + 0.5) / vec2(push.extent.xy)) * 2.0 - 1.0) - ubo.jitter.xy;
    vec4 ray   = ubo.inverse_projection * vec4(ndc, 0.0, 1.0);
    bool ortho = ubo.proj[3][3] > 0.5;
    float unit = ortho ? 1.0 / ray.w : 1.0 / -ray.z;
    vec2 base  = ray.xy * unit;
    vec2 stepX = ubo.inverse_projection[0].xy * (2.0 * unit / float(push.extent.x));
    vec2 stepY = ubo.inverse_projection[1].xy * (2.0 * unit / float(push.extent.y));

    vec3 eye      = ortho ? vec3(base, -viewDepth) : vec3(base, -1.0) * viewDepth;
    float centre  = ortho ? dot(normal.xy, base) : dot(normal, vec3(base, -1.0));
    vec3 across   = vec3(centre, dot(normal.xy, stepX), dot(normal.xy, stepY));
    float lift    = ortho ? -normal.z : 0.0;
    return Plane(eye, normal, slack, marked, pixel, across, lift, dot(normal, eye));
}

float planeWeight(Plane plane, ivec2 pixel, float marked) {
    if (!sameKind(plane.marked, marked)) {
        return 0.0;
    }
    vec2 shift  = vec2(pixel - plane.pixel);
    float depth = abs(marked);
    float side  = plane.across.x + dot(shift, plane.across.yz);
    float reach = ubo.proj[3][3] > 0.5 ? side + (plane.lift * depth) : side * depth;
    float apart = abs(reach - plane.facing);
    return clamp(1.0 - (apart / plane.slack), 0.0, 1.0);
}

const uint POINT_FACE_FIRST  = 1024u;
const uint POINT_FACE_LEVELS = 2560u;

ivec2 rayQuadTurn(uint frame) {
    return ivec2(int(((frame + 1u) >> 1u) & 1u), int(frame & 1u));
}

uint pointFaceOf(vec3 normal, uint rayFlags) {
    vec3 along = abs(normal);
    uint axis  = along.x > along.y ? (along.x > along.z ? 0u : 2u) : (along.y > along.z ? 1u : 2u);
    uint side  = (axis * 2u) + (normal[axis] > 0.0 ? 1u : 0u);
    return (rayFlags & RAY_OFF_GRID) != 0u ? side + 6u : side;
}

float pointPacked(float ratio, uint face) {
    uint level = uint(round(clamp(ratio, 0.0, 1.0) * float(POINT_FACE_LEVELS - 1u)));
    return unpackHalf2x16(POINT_FACE_FIRST + (face * POINT_FACE_LEVELS) + level).x;
}

float pointUnpacked(float stored, uint face) {
    if (stored <= 0.0) {
        return -1.0;
    }
    uint code = (packHalf2x16(vec2(stored, 0.0)) & 0xFFFFu) - POINT_FACE_FIRST;
    return code / POINT_FACE_LEVELS == face
               ? float(code % POINT_FACE_LEVELS) / float(POINT_FACE_LEVELS - 1u)
               : -1.0;
}
