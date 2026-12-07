#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

TEST_CASE(
    "a cluster becomes a record in absolute voxels", "[lights][pool]"
) {
    gfx::emitter_cluster cluster;
    cluster.add_voxel({3, 4, 5}, 255);
    cluster.add_voxel({10, 4, 5}, 85);

    const gfx::gpu_light_source record = gfx::light_source_of(cluster, {-1, 2, 0}, 4);

    CHECK(record.kind == gfx::light_source_kind::cluster);
    CHECK(record.low == vec3f{-61.0F, 132.0F, 5.0F});
    CHECK(record.high == vec3f{-53.0F, 133.0F, 6.0F});
    CHECK(record.reach == Approx(63.75F));
    CHECK(record.power == Approx(4.0F / 3.0F));
    CHECK(record.voxels == 2);
    CHECK(record.radiance == vec3f{});
    CHECK(record.centre.x == Approx(-64.0F + 5.25F));
    CHECK(record.centre.y == Approx(132.5F));

    CHECK(gfx::light_source_centre(record) == vec3f{-57.0F, 132.5F, 5.5F});
    CHECK(gfx::light_source_reach(record) > record.reach);
}

TEST_CASE(
    "nearer chunks show finer clusters", "[lights][pool]"
) {
    CHECK(gfx::emitter_level_for(0) == 0);
    CHECK(gfx::emitter_level_for(1) == 0);
    CHECK(gfx::emitter_level_for(2) == 1);
    CHECK(gfx::emitter_level_for(4) == 2);
    CHECK(gfx::emitter_level_for(5) == 3);
    CHECK(gfx::emitter_level_for(100) == 3);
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

    CHECK(gfx::light_range_allocator::capacity_for(300) == 512);
    CHECK(ranges.take(512) == gfx::light_range{.offset = 400, .capacity = 512});
}
