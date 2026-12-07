layout(set = 6, binding = 0) uniform usampler3D skyTable;
layout(set = 6, binding = 1) uniform sampler3D skyAtlas;

const uint SKY_UNKNOWN    = 16u;
const uint SKY_FIRST_PAGE = 32u;
const int SKY_WINDOW      = 16;
const int SKY_TABLE_MASK  = 127;
const uint SKY_ATLAS_X    = 64u;
const uint SKY_ATLAS_Y    = 32u;
const float SKY_LEVELS    = 15.0;

float skyLevelAt(ivec3 voxel) {
    ivec3 chunk = voxel >> 6;
    ivec3 rel   = chunk - ubo.sky_window.xyz;
    if (any(lessThan(rel, ivec3(0))) || any(greaterThanEqual(rel, ivec3(SKY_WINDOW)))) {
        return 1.0;
    }

    uint entry = texelFetch(skyTable, (voxel >> 3) & SKY_TABLE_MASK, 0).r;
    if (entry < SKY_UNKNOWN) {
        return float(entry) / SKY_LEVELS;
    }
    if (entry < SKY_FIRST_PAGE) {
        return 1.0;
    }

    uint page    = entry - SKY_FIRST_PAGE;
    ivec3 corner = ivec3(page % SKY_ATLAS_X, (page / SKY_ATLAS_X) % SKY_ATLAS_Y,
                         page / (SKY_ATLAS_X * SKY_ATLAS_Y)) * 8;
    return texelFetch(skyAtlas, corner + (voxel & 7), 0).r;
}

float skyLight(vec3 fromBase, vec3 normal) {
    vec3 at    = fromBase + (normal * 0.5) - 0.5 + vec3(ubo.occupancy_base.xyz * 64);
    ivec3 low  = ivec3(floor(at));
    vec3 blend = at - vec3(low);

    float level = 0.0;
    for (int corner = 0; corner < 8; ++corner) {
        ivec3 step   = ivec3(corner & 1, (corner >> 1) & 1, corner >> 2);
        vec3 weights = mix(1.0 - blend, blend, vec3(step));
        level += skyLevelAt(low + step) * weights.x * weights.y * weights.z;
    }
    return level;
}
