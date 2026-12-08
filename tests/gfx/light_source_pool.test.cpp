#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

TEST_CASE(
    "a point light is culled as a sphere around itself", "[lights][pool]"
) {
    const gfx::gpu_light_source record{
        .low    = {4.0F, 5.0F, 6.0F},
        .kind   = gfx::light_source_kind::point,
        .high   = {4.0F, 5.0F, 6.0F},
        .reach  = 12.0F,
        .centre = {4.0F, 5.0F, 6.0F},
        .power  = 1.0F,
        .voxels = 1,
    };

    CHECK(gfx::light_source_centre(record) == vec3f{4.0F, 5.0F, 6.0F});
    CHECK(gfx::light_source_reach(record) == Approx(12.0F));
}
