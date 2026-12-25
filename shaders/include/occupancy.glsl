const int OCCUPANCY_CHUNK_SHIFT  = 6;
const float OCCUPANCY_CHUNK      = 64.0;
const ivec3 OCCUPANCY_FINE_MASK  = ivec3(511, 511, 511);
const int OCCUPANCY_COARSE_MASK  = 127;
const int OCCUPANCY_STEP_LIMIT   = 192;
const float OCCUPANCY_NUDGE      = 1.0e-3;

layout(set = OCCUPANCY_SET, binding = 0) uniform OccupancyParams {
    ivec4 origin[3];
    uvec4 valid[288];
} occupancy;

layout(set = OCCUPANCY_SET, binding = 1) uniform usampler3D occupancyBricks[3];

layout(std430, set = OCCUPANCY_SET, binding = 2) readonly buffer ModelOccupancy {
    uint words[];
} modelOccupancy;

layout(set = OCCUPANCY_SET, binding = 3) uniform usampler3D occupancySway;

struct ModelVolume {
    ivec3 size;
    uint offset;
    uint rowWords;
};

ModelVolume modelVolumeOf(vec2 packed) {
    uint size = uint(packed.x + 0.5);
    ivec3 dims = ivec3(size & 255u, (size >> 8u) & 255u, (size >> 16u) & 255u);
    return ModelVolume(dims, uint(packed.y + 0.5), uint(dims.x + 31) >> 5u);
}

uint modelSolid(ModelVolume volume, ivec3 cell, uint beyond) {
    if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, volume.size))) {
        return beyond;
    }

    uint row  = uint(cell.y + (volume.size.y * cell.z)) * volume.rowWords;
    uint word = modelOccupancy.words[volume.offset + row + (uint(cell.x) >> 5u)];
    return (word >> (uint(cell.x) & 31u)) & 1u;
}

uint modelPatch(ModelVolume volume, ivec3 centre, ivec3 alongU, ivec3 alongV, uint beyond) {
    uint solid = 0u;
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            ivec3 cell = centre + ((i - 1) * alongU) + ((j - 1) * alongV);
            solid |= modelSolid(volume, cell, beyond) << uint((j * 3) + i);
        }
    }
    return solid;
}

struct OccupancyHit {
    bool found;
    ivec3 voxel;
    int level;
    int entryAxis;
    float distance;
};

int occupancyFirstValidBit(int level) {
    return level == 0 ? 0 : (level == 1 ? 4096 : 20480);
}

bool occupancyHolds(ivec3 chunk, int level) {
    int side    = occupancy.origin[level].w;
    uvec3 local = uvec3(chunk - occupancy.origin[level].xyz);
    return all(lessThan(local, uvec3(side, 16, side)));
}

ivec3 occupancyMask(int level, int bricks) {
    int side = occupancy.origin[level].w;
    return (ivec3(side, 16, side) * bricks) - 1;
}

bool occupancyKnows(ivec3 chunk, int level) {
    if (!occupancyHolds(chunk, level)) {
        return false;
    }

    int side   = occupancy.origin[level].w;
    ivec3 slot = chunk & (ivec3(side, 16, side) - 1);
    uint bit   = uint(occupancyFirstValidBit(level) + slot.x + (side * (slot.y + (16 * slot.z))));
    uint word  = occupancy.valid[bit >> 7u][(bit >> 5u) & 3u];
    return ((word >> (bit & 31u)) & 1u) != 0u;
}

uint occupancyBrickAt(ivec3 voxel, int level) {
    if (level == 0) {
        return texelFetch(occupancyBricks[0], (voxel >> 1) & OCCUPANCY_FINE_MASK, 0).r;
    }
    if (level == 1) {
        return texelFetch(occupancyBricks[1], (voxel >> 2) & occupancyMask(1, 16), 0).r;
    }
    return texelFetch(occupancyBricks[2], (voxel >> 3) & occupancyMask(2, 8), 0).r;
}

uint occupancySwayAt(ivec3 voxel) {
    return texelFetch(occupancySway, (voxel >> 3) & OCCUPANCY_COARSE_MASK, 0).r;
}

uint occupancyBrickBit(ivec3 cell) {
    return uint((cell.x & 1) | ((cell.y & 1) << 1) | ((cell.z & 1) << 2));
}

bool occupancyNear(ivec3 voxel) {
    return occupancyKnows(voxel >> OCCUPANCY_CHUNK_SHIFT, 0);
}

bool occupancySolid(ivec3 voxel) {
    return ((occupancyBrickAt(voxel, 0) >> occupancyBrickBit(voxel)) & 1u) != 0u;
}

struct OccupancyBricks {
    uint packed;
    uint parityU;
    uint parityV;
};

int faceAxisOf(vec3 normal) {
    vec3 along = abs(normal);
    return along.x > along.y ? (along.x > along.z ? 0 : 2) : (along.y > along.z ? 1 : 2);
}

uint faceSideOf(vec3 normal) {
    int axis = faceAxisOf(normal);
    return (uint(axis) * 2u) + (normal[axis] > 0.0 ? 1u : 0u);
}

ivec3 faceAcrossOf(int axis) {
    return axis == 0 ? ivec3(0, 1, 0) : (axis == 1 ? ivec3(0, 0, 1) : ivec3(1, 0, 0));
}

ivec3 faceDownOf(int axis) {
    return axis == 0 ? ivec3(0, 0, 1) : (axis == 1 ? ivec3(1, 0, 0) : ivec3(0, 1, 0));
}

vec3 faceSpaceOf(vec3 position, int axis) {
    return axis == 0 ? position.yzx : (axis == 1 ? position.zxy : position);
}

int faceDepthOf(ivec3 position, int axis) {
    return axis == 0 ? position.x : (axis == 1 ? position.y : position.z);
}

uint occupancyParityAlong(ivec3 odd, ivec3 unit) {
    ivec3 held = odd & unit;
    return uint(held.x | held.y | held.z);
}

OccupancyBricks occupancyBricksAround(ivec3 centre, ivec3 across, ivec3 down) {
    ivec3 corner = centre - across - down;
    ivec3 brick  = corner >> 1;

    uint low       = texelFetch(occupancyBricks[0], brick & OCCUPANCY_FINE_MASK, 0).r;
    uint alongU    = texelFetch(occupancyBricks[0], (brick + across) & OCCUPANCY_FINE_MASK, 0).r;
    uint alongV    = texelFetch(occupancyBricks[0], (brick + down) & OCCUPANCY_FINE_MASK, 0).r;
    uint alongBoth = texelFetch(occupancyBricks[0], (brick + across + down) & OCCUPANCY_FINE_MASK, 0).r;

    ivec3 odd = corner & 1;
    return OccupancyBricks(
        low | (alongU << 8u) | (alongV << 16u) | (alongBoth << 24u),
        occupancyParityAlong(odd, across), occupancyParityAlong(odd, down)
    );
}

uint occupancyLayerBits(int layer, int axis) {
    const uint LOW_HALF[3] = uint[3](0x55555555u, 0x33333333u, 0x0F0F0F0Fu);
    return (layer & 1) == 0 ? LOW_HALF[axis] : ~LOW_HALF[axis];
}

uint occupancyLayerCells(uint packed, int layer, int axis) {
    uint odd = uint(layer & 1);

    if (axis == 0) {
        uint spread = (packed >> odd) & 0x55555555u;
        uint paired = (spread | (spread >> 1u)) & 0x33333333u;
        return (paired | (paired >> 2u)) & 0x0F0F0F0Fu;
    }
    if (axis == 1) {
        uint held = (packed >> (odd << 1u)) & 0x33333333u;
        return (held & 0x01010101u) | ((held >> 3u) & 0x02020202u) | ((held << 1u) & 0x04040404u) |
               ((held >> 2u) & 0x08080808u);
    }
    return (packed >> (odd << 2u)) & 0x0F0F0F0Fu;
}

uint occupancyPatch(OccupancyBricks held, int layer, int axis) {
    uint cells = occupancyLayerCells(held.packed, layer, axis);

    uint grid = (cells & 0x3u) | ((cells >> 6u) & 0xCu) | ((cells << 2u) & 0x30u) |
                ((cells >> 4u) & 0xC0u) | ((cells >> 8u) & 0x300u) | ((cells >> 14u) & 0xC00u) |
                ((cells >> 6u) & 0x3000u) | ((cells >> 12u) & 0xC000u);

    uint first = (held.parityV << 2u) + held.parityU;
    return ((grid >> first) & 7u) | (((grid >> (first + 4u)) & 7u) << 3u) |
           (((grid >> (first + 8u)) & 7u) << 6u);
}

uint occupancyWindow(ivec3 first, ivec3 across, ivec3 down, int layer, int axis) {
    ivec3 brick = first >> 1;
    ivec3 odd   = first & 1;
    int oddU    = int(occupancyParityAlong(odd, across));
    int oddV    = int(occupancyParityAlong(odd, down));
    uint window = 0u;
    for (int j = 0; j < 2 + oddV; ++j) {
        ivec3 row   = brick + (down * j);
        uint packed = texelFetch(occupancyBricks[0], row & OCCUPANCY_FINE_MASK, 0).r |
                      (texelFetch(occupancyBricks[0], (row + across) & OCCUPANCY_FINE_MASK, 0).r << 8u);
        if (oddU != 0) {
            packed |= texelFetch(occupancyBricks[0], (row + (across * 2)) & OCCUPANCY_FINE_MASK, 0).r << 16u;
        }
        uint held = occupancyLayerCells(packed, layer, axis);
        int line  = (2 * j) - oddV;
        for (int i = 0; i < 2 + oddU; ++i) {
            uint cells = (held >> uint(8 * i)) & 15u;
            uint upper = (((cells & 3u) << uint(2 * i)) >> uint(oddU)) & 15u;
            uint lower = ((((cells >> 2u) & 3u) << uint(2 * i)) >> uint(oddU)) & 15u;
            window |= line >= 0 ? upper << uint(4 * line) : 0u;
            window |= line < 3 ? lower << uint(4 * (line + 1)) : 0u;
        }
    }
    return window;
}

OccupancyHit marchOccupancy(
    ivec3 baseChunk, vec3 origin, vec3 direction, float maxDistance, int finestLevel
) {
    const float never = 1.0e30;

    ivec3 baseVoxel = baseChunk << OCCUPANCY_CHUNK_SHIFT;

    float travelled = 0.0;
    int entryAxis   = -1;
    bvec3 moving    = notEqual(direction, vec3(0.0));
    vec3 inverse    = 1.0 / mix(vec3(1.0), direction, moving);
    vec3 ahead      = vec3(greaterThan(direction, vec3(0.0)));

    ivec3 knownChunk = ivec3(-2147483647);
    bvec3 known      = bvec3(false);
    int finest       = -1;

    int taken = 0;
    for (; taken < OCCUPANCY_STEP_LIMIT; ++taken) {
        vec3 at     = origin + (direction * travelled);
        ivec3 voxel = baseVoxel + ivec3(floor(at));

        ivec3 chunk = voxel >> OCCUPANCY_CHUNK_SHIFT;

        if (chunk != knownChunk) {
            known = bvec3(
                finestLevel <= 0 && occupancyKnows(chunk, 0),
                finestLevel <= 1 && occupancyKnows(chunk, 1), occupancyKnows(chunk, 2)
            );
            finest     = known.x ? 0 : (known.y ? 1 : (known.z ? 2 : -1));
            knownChunk = chunk;
        }

        float box = OCCUPANCY_CHUNK;
        if (finest >= 0) {
            uint coarse = known.z ? occupancyBrickAt(voxel, 2) : 1u;
            uint middle = known.y && finest <= 1 ? occupancyBrickAt(voxel, 1) : 1u;
            uint fine   = finest == 0 ? occupancyBrickAt(voxel, 0) : 1u;
            if (finest < 2 && coarse == 0u) {
                box = float(2 << 2);
            } else if (finest < 1 && middle == 0u) {
                box = float(2 << 1);
            } else {
                uint brick = finest == 0 ? fine : finest == 1 ? middle : coarse;
                ivec3 cell = voxel >> finest;
                if (brick == 0u) {
                    box = float(2 << finest);
                } else if (((brick >> occupancyBrickBit(cell)) & 1u) != 0u) {
                    return OccupancyHit(true, voxel, finest, entryAxis, travelled);
                } else {
                    box = float(1 << finest);
                }
            }
        }

        vec3 wall      = (floor(at * (1.0 / box)) + ahead) * box;
        vec3 reaches   = mix(vec3(never), (wall - origin) * inverse, moving);
        float leavesAt = min(reaches.x, min(reaches.y, reaches.z));
        if (leavesAt < never) {
            entryAxis = reaches.x == leavesAt ? 0 : (reaches.y == leavesAt ? 1 : 2);
        }

        travelled = max(leavesAt, travelled) + OCCUPANCY_NUDGE;
        if (travelled > maxDistance) {
            break;
        }
    }

    return OccupancyHit(false, ivec3(0), 0, -1, maxDistance);
}
