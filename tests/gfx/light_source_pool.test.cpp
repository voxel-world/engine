#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

TEST_CASE(
    "a light shape keeps its size, open faces and kind", "[lights][pool]"
) {
    const uint32 box = gfx::pack_light_shape({1, 64, 17}, 0b101101, gfx::light_source_kind::box);
    CHECK(gfx::light_shape_size(box) == vec3i{1, 64, 17});
    CHECK(gfx::light_shape_open(box) == 0b101101);
    CHECK(gfx::light_shape_kind(box) == gfx::light_source_kind::box);

    const uint32 point = gfx::pack_light_shape({1, 1, 1}, 0, gfx::light_source_kind::point);
    CHECK(gfx::light_shape_kind(point) == gfx::light_source_kind::point);
    CHECK(gfx::light_shape_open(point) == 0);
}

TEST_CASE(
    "an area light becomes a record in absolute voxels", "[lights][pool]"
) {
    const vw::content::area_light light{
        .low        = {3, 4, 5},
        .size       = {8, 1, 8},
        .color      = color_ids::red[8],
        .level      = 15,
        .open_faces = spatial::cube::all_faces_mask,
        .voxels     = 64,
    };
    const gfx::light_source_look look{
        .lamp_colour     = {1.0F, 0.5F, 0.25F},
        .intensity       = 2.0F,
        .tint_saturation = 0.0F,
        .reach_per_level = 1.5F,
    };

    const gfx::gpu_light_source record =
        gfx::light_source_of(light, {-1, 2, 0}, default_voxel_catalog().colors, look);

    CHECK(record.low == vec3f{-61.0F, 132.0F, 5.0F});
    CHECK(gfx::light_shape_size(record.shape) == vec3i{8, 1, 8});
    CHECK(record.reach == Approx(22.5F));
    CHECK(record.radiance.x == Approx(2.0F));
    CHECK(record.radiance.y == Approx(1.0F));
    CHECK(record.radiance.z == Approx(0.5F));

    CHECK(gfx::light_source_centre(record) == vec3f{-57.0F, 132.5F, 9.0F});
    CHECK(gfx::light_source_reach(record) > record.reach);
}

TEST_CASE(
    "a dimmer level gives a dimmer and shorter light", "[lights][pool]"
) {
    vw::content::area_light light{
        .low = {0, 0, 0}, .size = {1, 1, 1}, .color = color_ids::amber[8], .level = 15, .voxels = 1
    };
    const gfx::light_source_look look{};
    const auto bright = gfx::light_source_of(light, {}, default_voxel_catalog().colors, look);
    light.level       = 5;
    const auto dim    = gfx::light_source_of(light, {}, default_voxel_catalog().colors, look);

    CHECK(dim.reach == Approx(bright.reach / 3.0F));
    CHECK(dim.radiance.x == Approx(bright.radiance.x / 3.0F));
}

TEST_CASE(
    "the range allocator reuses freed ranges of the same size", "[lights][pool]"
) {
    gfx::light_range_allocator ranges{256};

    CHECK(gfx::light_range_allocator::capacity_for(1) == 2);
    CHECK(gfx::light_range_allocator::capacity_for(3) == 4);
    CHECK(gfx::light_range_allocator::capacity_for(128) == 128);
    CHECK(ranges.take(0) == gfx::light_range{});

    const gfx::light_range first  = ranges.take(5);
    const gfx::light_range second = ranges.take(100);
    CHECK(first == gfx::light_range{.offset = 256, .capacity = 8});
    CHECK(second == gfx::light_range{.offset = 264, .capacity = 128});
    CHECK(ranges.span() == 392);

    ranges.give_back(first);
    CHECK(ranges.take(7) == first);
    CHECK(ranges.take(8).offset == 392);
    CHECK(ranges.span() == 400);
}
