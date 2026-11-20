#include <catch2/catch_test_macros.hpp>

import vw.core;
import vw.gfx;

TEST_CASE(
    "the shown code is the low six bits of a state", "[voxels][state]"
) {
    REQUIRE(vw::gfx::shown_code(vw::voxel_state{}) == 0);
    REQUIRE(vw::gfx::shown_code(vw::voxel_state{5}) == 5);
    REQUIRE(vw::gfx::shown_code(vw::voxel_state{63}) == 63);
    REQUIRE(vw::gfx::shown_code(vw::voxel_state{64 + 5}) == 5);
}
