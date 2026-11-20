#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

import std;

import vw.core;
import vw.world;

using namespace vw;
using namespace vw::physics;
using Catch::Approx;

namespace {

constexpr float32 body_width  = 12.0F;
constexpr float32 body_height = 28.0F;

struct heights {
    std::function<int32(int32, int32)> top_voxel;

    [[nodiscard]] auto operator()(
        int32 vx, int32 vy, int32 vz
    ) const -> bool {
        return vy < top_voxel(vx, vz);
    }
};

auto under(
    float32 x, float32 z
) -> footprint {
    return {.x = x, .z = z, .half_x = body_width * 0.5F, .half_z = body_width * 0.5F};
}

auto step_along_x(
    int32 from_voxel, int32 rise
) -> heights {
    return {[=](int32 vx, int32) { return vx >= from_voxel ? rise : 0; }};
}

}  // namespace

TEST_CASE(
    "on flat ground the body stands at the ground", "[physics][footing]"
) {
    const float32 voxel_size = GENERATE(8.0F, 16.0F);
    const heights flat{[](int32, int32) { return 3; }};

    const float32 x = GENERATE(0.0F, 3.3F, 7.9F, 20.5F);
    const auto seen =
        footing_under(flat, voxel_size, under(x, 5.1F), 3.0F * voxel_size, voxel_size);

    REQUIRE(seen.found);
    REQUIRE(seen.stand == Approx(3.0F * voxel_size));
}

TEST_CASE(
    "a step counts from the moment the footprint touches it", "[physics][footing]"
) {
    const float32 voxel_size = GENERATE(8.0F, 16.0F);
    const heights step       = step_along_x(4, 1);
    const float32 face       = 4.0F * voxel_size;
    const float32 half       = body_width * 0.5F;

    REQUIRE(
        footing_under(step, voxel_size, under(face - half - 0.5F, 0.0F), 0.0F, voxel_size).stand ==
        Approx(0.0F)
    );
    REQUIRE(
        footing_under(step, voxel_size, under(face - half + 0.1F, 0.0F), 0.0F, voxel_size).stand ==
        Approx(voxel_size)
    );
    REQUIRE(
        footing_under(step, voxel_size, under(face + half + 0.5F, 0.0F), voxel_size, voxel_size)
            .stand == Approx(voxel_size)
    );
}

TEST_CASE(
    "the edge of a cliff holds until the whole body is past it", "[physics][footing]"
) {
    const float32 voxel_size = GENERATE(8.0F, 16.0F);
    const heights cliff      = step_along_x(4, -9);
    const float32 face       = 4.0F * voxel_size;
    const float32 half       = body_width * 0.5F;

    const auto on_the_edge = footing_under(cliff, voxel_size, under(face, 0.0F), 0.0F, voxel_size);
    REQUIRE(on_the_edge.found);
    REQUIRE(on_the_edge.stand == Approx(0.0F));

    const auto by_a_sliver =
        footing_under(cliff, voxel_size, under(face + half - 0.1F, 0.0F), 0.0F, voxel_size);
    REQUIRE(by_a_sliver.found);
    REQUIRE(by_a_sliver.stand == Approx(0.0F));

    const auto past =
        footing_under(cliff, voxel_size, under(face + half + 0.1F, 0.0F), 0.0F, voxel_size);
    REQUIRE_FALSE(past.found);
}

TEST_CASE(
    "a wall is not footing, from beside it or from inside, and the body does not fit into it",
    "[physics][footing]"
) {
    const float32 voxel_size = GENERATE(8.0F, 16.0F);
    const heights wall       = step_along_x(4, 2);
    const float32 face       = 4.0F * voxel_size;
    const float32 half       = body_width * 0.5F;

    const auto beside = under(face - half - 0.05F, 0.0F);
    const auto inside = under(face - half + 1.0F, 0.0F);
    const auto buried = under(face + half + 2.0F * voxel_size, 0.0F);

    REQUIRE(footing_under(wall, voxel_size, beside, 0.0F, voxel_size).stand == Approx(0.0F));
    REQUIRE(footing_under(wall, voxel_size, inside, 0.0F, voxel_size).stand == Approx(0.0F));
    REQUIRE_FALSE(footing_under(wall, voxel_size, buried, 0.0F, voxel_size).found);
    REQUIRE(body_fits(wall, voxel_size, beside, voxel_size, body_height));
    REQUIRE_FALSE(body_fits(wall, voxel_size, inside, voxel_size, body_height));

    const auto a_step = step_along_x(4, 1);
    REQUIRE(body_fits(a_step, voxel_size, inside, voxel_size, body_height));
}

TEST_CASE(
    "a roof overhead is not footing", "[physics][footing]"
) {
    const float32 voxel_size = 8.0F;
    const auto bridged       = [](int32, int32 vy, int32) { return vy < 0 || vy == 6; };

    const auto seen = footing_under(bridged, voxel_size, under(3.0F, 3.0F), 0.0F, voxel_size);

    REQUIRE(seen.found);
    REQUIRE(seen.stand == Approx(0.0F));
    REQUIRE(body_fits(bridged, voxel_size, under(3.0F, 3.0F), voxel_size, body_height));
    REQUIRE_FALSE(
        body_fits(bridged, voxel_size, under(3.0F, 3.0F), voxel_size, 6.0F * voxel_size + 1.0F)
    );
}
