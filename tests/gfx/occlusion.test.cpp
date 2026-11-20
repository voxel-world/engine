#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.gfx;

using namespace vw;

TEST_CASE(
    "the occluder pyramid halves down to one texel and packs its levels back to back", "[occlusion]"
) {
    const gfx::occluder_pyramid pyramid = gfx::pyramid_over(96, 54, 8);

    REQUIRE(pyramid.corner_count() == 97 * 55);
    REQUIRE(
        pyramid.levels[0] == gfx::occluder_level{.offset = 97 * 55 * 8, .width = 96, .height = 54}
    );

    int32 next = pyramid.levels[0].offset;
    for (uint32 level = 0; level < pyramid.level_count; ++level) {
        const gfx::occluder_level& held = pyramid.levels[level];
        REQUIRE(held.offset == next);
        next += held.width * held.height;

        if (level > 0) {
            const gfx::occluder_level& finer = pyramid.levels[level - 1];
            REQUIRE(held.width == (finer.width + 1) / 2);
            REQUIRE(held.height == (finer.height + 1) / 2);
        }
    }

    const gfx::occluder_level& top = pyramid.levels[pyramid.level_count - 1];
    REQUIRE(top.width == 1);
    REQUIRE(top.height == 1);
    REQUIRE(pyramid.depth_count == static_cast<uint32>(next));
    REQUIRE(pyramid.level_count == 8);
}

TEST_CASE(
    "an odd pyramid still ends in a single texel", "[occlusion]"
) {
    const gfx::occluder_pyramid pyramid = gfx::pyramid_over(5, 3, 1);

    REQUIRE(pyramid.level_count == 4);
    REQUIRE(pyramid.levels[1] == gfx::occluder_level{.offset = 24 + 15, .width = 3, .height = 2});
    REQUIRE(pyramid.levels[3].width == 1);
    REQUIRE(pyramid.levels[3].height == 1);
}

TEST_CASE(
    "a mesh knows the box its quads reach and nothing beyond it", "[occlusion][mesh]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, 64, 64, 64};
    m.set_voxel(10, 20, 30, color_ids::gray[10]);
    m.set_voxel(11, 20, 30, color_ids::gray[10]);
    m.set_voxel(40, 22, 33, color_ids::gray[4]);

    const gfx::mesh simple =
        gfx::simple_mesh_generator::generate_mesh_data({.voxels = m.read_view()});
    REQUIRE(simple.reach_min == vec3i{10, 20, 30});
    REQUIRE(simple.reach_max == vec3i{41, 23, 34});
    REQUIRE_FALSE(simple.sways);

    gfx::mesh_generation_storage storage;
    const gfx::mesh greedy =
        gfx::greedy_mesh_generator::generate_mesh_data(storage, {.voxels = m.read_view()});
    REQUIRE(greedy.reach_min == simple.reach_min);
    REQUIRE(greedy.reach_max == simple.reach_max);

    const gfx::mesh coarse = gfx::greedy_mesh_generator::generate_mesh_data(
        storage, {.voxels = m.read_view()}, {.lod_step = 4}
    );
    REQUIRE(coarse.reach_min.x <= 8);
    REQUIRE(coarse.reach_max.x >= 44);
    REQUIRE(coarse.reach_min.y <= 20);
    REQUIRE(coarse.reach_max.y >= 23);
}

TEST_CASE(
    "a mesh with foliage says so and an empty one reaches nowhere", "[occlusion][mesh]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model leafy{ids, pages, 64, 64, 64};
    leafy.set_voxel(5, 5, 5, color_ids::green[3], material_ids::leaves);
    REQUIRE(gfx::simple_mesh_generator::generate_mesh_data({.voxels = leafy.read_view()}).sways);

    vw::content::model empty{ids, pages, 64, 64, 64};
    const gfx::mesh none =
        gfx::simple_mesh_generator::generate_mesh_data({.voxels = empty.read_view()});
    REQUIRE(none.quads.empty());
    REQUIRE(none.reach_min == vec3i{});
    REQUIRE(none.reach_max == vec3i{});
}

TEST_CASE(
    "mesh culling keeps tight geometry instead of the coarse visual fallback", "[occlusion][bounds]"
) {
    gfx::mesh_allocation mesh{};
    mesh.quad_count = 1;
    mesh.reach_min  = {};
    mesh.reach_max  = {8.0F, 16.0F, 4.0F};
    const spatial::aabb coarse{vec3f{-1000.0F}, vec3f{1000.0F}};
    transform placed;
    placed.set_position({3.0F, 5.0F, 7.0F});
    const auto bounds = gfx::mesh_instance_bounds(mesh, placed.calc_matrix(), coarse);
    REQUIRE(bounds.min == vec3f{3.0F, 5.0F, 7.0F});
    REQUIRE(bounds.max == vec3f{11.0F, 21.0F, 11.0F});
    mesh.quad_count     = 0;
    const auto fallback = gfx::mesh_instance_bounds(mesh, placed.calc_matrix(), coarse);
    REQUIRE(fallback.min == coarse.min);
    REQUIRE(fallback.max == coarse.max);
}

TEST_CASE(
    "foliage mesh culling contains world sway under anisotropic and sheared transforms",
    "[occlusion][bounds]"
) {
    gfx::mesh_allocation mesh{};
    mesh.quad_count = 1;
    mesh.sways      = true;
    mesh.reach_min  = {-1.0F, -1.0F, -1.0F};
    mesh.reach_max  = {9.0F, 17.0F, 5.0F};

    mat4f scaled       = math::identity_matrix();
    scaled[0, 0]       = 10.0F;
    scaled[1, 1]       = 0.1F;
    scaled[2, 2]       = 2.0F;
    mat4f sheared      = scaled;
    sheared[0, 1]      = 0.7F;
    sheared[1, 0]      = -0.2F;
    sheared[2, 0]      = 0.3F;
    sheared[0, 3]      = 7.0F;
    const auto rotated = math::rotation_matrix(math::euler_to_quat({0.4F, 0.7F, -0.2F})) * scaled;

    for (const auto& matrix : std::array{scaled, sheared, rotated}) {
        const float32 scale = math::length(vec3f{matrix[0, 0], matrix[1, 0], matrix[2, 0]});
        const auto bounds   = gfx::mesh_instance_bounds(mesh, matrix, {});
        for (uint32 corner = 0; corner < 8; ++corner) {
            const vec3f point = matrix *
                vec3f{
                    (corner & 1U) != 0 ? 8.0F : 0.0F,
                    (corner & 2U) != 0 ? 16.0F : 0.0F,
                    (corner & 4U) != 0 ? 4.0F : 0.0F,
                };
            for (uint32 gust = 0; gust < 8; ++gust) {
                const vec3f offset{
                    (gust & 1U) != 0 ? scale : -scale,
                    (gust & 2U) != 0 ? scale * 0.35F : -scale * 0.35F,
                    (gust & 4U) != 0 ? scale : -scale,
                };
                const vec3f swayed = point + offset;
                CHECK(swayed.x >= bounds.min.x - 0.0001F);
                CHECK(swayed.y >= bounds.min.y - 0.0001F);
                CHECK(swayed.z >= bounds.min.z - 0.0001F);
                CHECK(swayed.x <= bounds.max.x + 0.0001F);
                CHECK(swayed.y <= bounds.max.y + 0.0001F);
                CHECK(swayed.z <= bounds.max.z + 0.0001F);
            }
        }
    }
}

TEST_CASE(
    "uniform foliage keeps its existing one voxel culling reserve", "[occlusion][bounds]"
) {
    gfx::mesh_allocation mesh{};
    mesh.quad_count = 1;
    mesh.sways      = true;
    mesh.reach_min  = {-1.0F, -1.0F, -1.0F};
    mesh.reach_max  = {2.0F, 2.0F, 2.0F};
    transform placed;
    placed.set_scale({16.0F, 16.0F, 16.0F});
    const auto bounds = gfx::mesh_instance_bounds(mesh, placed.calc_matrix(), {});
    REQUIRE(bounds.min == vec3f{-16.0F, -16.0F, -16.0F});
    REQUIRE(bounds.max == vec3f{32.0F, 32.0F, 32.0F});
}
