const int CANDIDATE_PAGE_SIDE     = 8;
const int CANDIDATE_TABLE_SIDE    = 64;
const uint CANDIDATE_PAGE_LIMIT   = 16384u;
const uint CANDIDATES_PER_PAGE    = 16u;
const int DIRECT_RADIUS_CHUNKS    = 3;
const float DIRECT_FADE_VOXELS    = 32.0;
const uint CANDIDATE_CLAIMED      = 0xFFFFFFFFu;
const uint CANDIDATE_OVERFLOW     = 0xFFFFFFFEu;
const uint CANDIDATE_DYNAMIC      = 0x80000000u;
const int CANDIDATE_OFFSET_ZERO   = 32768;
const float CANDIDATE_RECEIVER_LIFT = 0.01;

struct LightCandidate {
    uint where;
    uint what;
    float pdf;
};

vec3 lightCandidatePoint(vec3 voxel, vec3 normal) {
    return voxel + (normal * CANDIDATE_RECEIVER_LIFT);
}

ivec3 lightCandidatePage(vec3 voxel) {
    return ivec3(floor(voxel / float(CANDIDATE_PAGE_SIDE)));
}

uint lightCandidateCell(ivec3 page) {
    ivec3 wrapped = ((page % CANDIDATE_TABLE_SIDE) + CANDIDATE_TABLE_SIDE) % CANDIDATE_TABLE_SIDE;
    return uint(wrapped.x + (CANDIDATE_TABLE_SIDE * (wrapped.y + (CANDIDATE_TABLE_SIDE * wrapped.z))));
}

bool lightCandidateInReach(ivec3 page, ivec3 eyeChunk) {
    ivec3 chunk = page >> 3;
    ivec3 apart = abs(chunk - eyeChunk);
    return max(apart.x, max(apart.y, apart.z)) <= DIRECT_RADIUS_CHUNKS;
}

float directZone(vec3 fromEye) {
    vec3 apart  = abs(fromEye);
    float reach = float(DIRECT_RADIUS_CHUNKS * CANDIDATE_PAGE_SIDE * 8);
    return clamp((reach - max(apart.x, max(apart.y, apart.z))) / DIRECT_FADE_VOXELS, 0.0, 1.0);
}

ivec3 lightCandidateAnchor(ivec3 page) {
    return page * CANDIDATE_PAGE_SIDE;
}

LightCandidate packFaceCandidate(ivec3 cell, uint facing, uint level, ivec3 anchor, float pdf) {
    uvec3 offset = uvec3((cell - anchor) + CANDIDATE_OFFSET_ZERO) & 0xFFFFu;
    return LightCandidate(
        offset.x | (offset.y << 16u), offset.z | (facing << 16u) | (level << 19u), pdf
    );
}

LightCandidate packDynamicCandidate(uint light, float pdf) {
    return LightCandidate(light, CANDIDATE_DYNAMIC, pdf);
}

bool candidateIsDynamic(LightCandidate candidate) {
    return (candidate.what & CANDIDATE_DYNAMIC) != 0u;
}

ivec3 candidateCell(LightCandidate candidate, ivec3 anchor) {
    ivec3 offset = ivec3(
        int(candidate.where & 0xFFFFu), int(candidate.where >> 16u), int(candidate.what & 0xFFFFu)
    );
    return anchor + offset - CANDIDATE_OFFSET_ZERO;
}

uint candidateFacing(LightCandidate candidate) {
    return (candidate.what >> 16u) & 7u;
}

uint candidateLevel(LightCandidate candidate) {
    return (candidate.what >> 19u) & 255u;
}

#ifdef LIGHT_CANDIDATES_SET
layout(set = LIGHT_CANDIDATES_SET, binding = 0, std430) readonly buffer CandidateTable {
    uint entries[];
} candidateTable;

layout(set = LIGHT_CANDIDATES_SET, binding = 1, std430) readonly buffer Candidates {
    LightCandidate items[];
} candidates;

uint lightCandidateSlot(ivec3 page) {
    uint entry = candidateTable.entries[lightCandidateCell(page)];
    return entry == 0u || entry >= CANDIDATE_OVERFLOW ? 0xFFFFFFFFu : entry - 1u;
}
#endif
