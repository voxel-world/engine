#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;

TEST_CASE(
    "direct light covers every pixel with a half-size cell", "[lights][direct]"
) {
    CHECK(gfx::direct_cells_of({1920, 1080}) == vec2<uint32>{960, 540});
    CHECK(gfx::direct_cells_of({1921, 1081}) == vec2<uint32>{961, 541});
    CHECK(gfx::direct_cells_of({1, 1}) == vec2<uint32>{1, 1});
}

TEST_CASE(
    "direct light push carries extent, frame, flags and tuning", "[lights][direct]"
) {
    const gfx::direct_rays_push push =
        gfx::direct_rays_push_of({800, 600}, 42, gfx::direct_flags::fresh | gfx::direct_flags::raw);
    CHECK(
        push.extent == vec4<uint32>{800, 600, 42, gfx::direct_flags::fresh | gfx::direct_flags::raw}
    );
    CHECK(push.tune.x == static_cast<float32>(gfx::direct_history_frames));
    CHECK(push.tune.y == gfx::direct_spatial_cells);
    CHECK(push.tune.z == static_cast<float32>(gfx::direct_spatial_taps));
    CHECK(push.tune.w == static_cast<float32>(gfx::direct_initial_draws));
    CHECK((gfx::direct_flags::spatial & (gfx::direct_flags::fresh | gfx::direct_flags::raw)) == 0);
}

TEST_CASE(
    "direct light reference probes cover the frame", "[lights][direct]"
) {
    CHECK(gfx::direct_probes_of({1920, 1080}) == vec2<uint32>{120, 68});
    CHECK(gfx::direct_probes_of({16, 16}) == vec2<uint32>{1, 1});
    CHECK(gfx::direct_probes_of({17, 1}) == vec2<uint32>{2, 1});
}
