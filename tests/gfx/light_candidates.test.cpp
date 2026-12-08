#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;

TEST_CASE(
    "a light candidate keeps its face relative to the page", "[lights][candidates]"
) {
    const vec3i page   = {-3, 7, 12};
    const vec3i anchor = gfx::light_candidate_anchor(page);
    REQUIRE(anchor == vec3i{-24, 56, 96});

    for (const spatial::cube::face facing :
         {spatial::cube::face::pos_x, spatial::cube::face::neg_y, spatial::cube::face::neg_z}) {
        const gfx::light_candidate_face face{
            .cell = anchor + vec3i{-70, 63, 1}, .facing = facing, .level = 255
        };
        const gfx::gpu_light_candidate packed = gfx::pack_light_candidate(face, anchor, 0.25F);
        CHECK(packed.pdf == 0.25F);
        const auto unpacked = gfx::unpack_light_candidate(packed, anchor);
        REQUIRE(std::holds_alternative<gfx::light_candidate_face>(unpacked));
        CHECK(std::get<gfx::light_candidate_face>(unpacked) == face);
    }

    const gfx::gpu_light_candidate dynamic = gfx::pack_light_candidate(17U, 0.5F);
    const auto light                       = gfx::unpack_light_candidate(dynamic, anchor);
    REQUIRE(std::holds_alternative<uint32>(light));
    CHECK(std::get<uint32>(light) == 17U);
}

TEST_CASE(
    "candidate pages cover the direct radius without sharing a cell", "[lights][candidates]"
) {
    CHECK(gfx::light_candidate_page({-0.01F, 0.0F, 7.99F}) == vec3i{-1, 0, 0});
    CHECK(gfx::light_candidate_page({8.0F, -8.0F, 15.5F}) == vec3i{1, -1, 1});

    const vec3f lifted = gfx::light_candidate_point({8.0F, 4.0F, 4.0F}, {-1.0F, 0.0F, 0.0F});
    CHECK(gfx::light_candidate_page(lifted) == vec3i{0, 0, 0});

    const vec3i eye                 = {-5, 2, 9};
    constexpr int32 pages_per_chunk = gfx::emitter_chunk_side / gfx::candidate_page_side;
    constexpr int32 reach           = gfx::direct_radius_chunks * pages_per_chunk;
    const vec3i first               = eye * pages_per_chunk - vec3i{reach, reach, reach};
    const int32 span                = (2 * reach) + pages_per_chunk;

    std::vector<uint8> seen(gfx::candidate_table_cells, 0);
    for (int32 z = -1; z <= span; ++z) {
        for (int32 y = -1; y <= span; ++y) {
            for (int32 x = -1; x <= span; ++x) {
                const vec3i page  = first + vec3i{x, y, z};
                const bool inside = x >= 0 && y >= 0 && z >= 0 && x < span && y < span && z < span;
                CHECK(gfx::light_candidate_in_reach(page, eye) == inside);
                if (!inside) {
                    continue;
                }
                const uint32 cell = gfx::light_candidate_cell(page);
                REQUIRE(cell < gfx::candidate_table_cells);
                CHECK(seen[cell] == 0);
                seen[cell] = 1;
            }
        }
    }
}

TEST_CASE(
    "direct light fades out before the edge of the candidate pages", "[lights][candidates]"
) {
    const auto reach = static_cast<float32>(gfx::direct_radius_chunks * gfx::emitter_chunk_side);
    CHECK(gfx::direct_zone({0.0F, 0.0F, 0.0F}) == 1.0F);
    CHECK(gfx::direct_zone({reach - gfx::direct_fade_voxels, 0.0F, 0.0F}) == 1.0F);
    CHECK(gfx::direct_zone({0.0F, -(reach - (gfx::direct_fade_voxels * 0.5F)), 0.0F}) == 0.5F);
    CHECK(gfx::direct_zone({0.0F, 0.0F, reach}) == 0.0F);
    CHECK(gfx::direct_zone({reach * 2.0F, 1.0F, 1.0F}) == 0.0F);

    const int32 chunk = gfx::emitter_chunk_side;
    for (int32 eye = 0; eye < chunk; eye += 7) {
        for (int32 apart = 0; apart <= static_cast<int32>(reach) + chunk; apart += 5) {
            const vec3i voxel{eye + apart, 0, 0};
            const vec3f from_eye{static_cast<float32>(voxel.x - eye) + 0.5F, 0.0F, 0.0F};
            if (gfx::direct_zone(from_eye) <= 0.0F) {
                continue;
            }
            const vec3i page =
                gfx::light_candidate_page({static_cast<float32>(voxel.x) + 0.5F, 0.5F, 0.5F});
            CHECK(gfx::light_candidate_in_reach(page, {eye / chunk, 0, 0}));
        }
    }
}
