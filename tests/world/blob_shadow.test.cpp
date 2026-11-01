#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;

using namespace vw;
using namespace vw::ecs;

TEST_CASE(
    "blob authored projection keeps independent defaults", "[world][blob-shadow]"
) {
    const blob_shadow_component blob{10.0F, 20.0F, 0.6F};
    const auto projection = blob_projection_of(blob, transform{}.calc_matrix());

    REQUIRE(projection.position == vec3f{});
    REQUIRE(projection.height == 48.0F);
    REQUIRE(blob.radius == 10.0F);
    REQUIRE(blob.fall == 20.0F);
    REQUIRE(blob.strength == 0.6F);
    REQUIRE_FALSE(blob.use_model_bounds);
}

TEST_CASE(
    "blob fighter anchor preserves authored feet", "[world][blob-shadow]"
) {
    const blob_shadow_component blob{
        .anchor = {0.0F, -0.5F, 0.0F},
        .height = 28.0F,
    };
    transform shown;
    shown.set_position({11.0F, 30.0F, 19.0F});

    const auto projection = blob_projection_of(blob, shown.calc_matrix());

    REQUIRE(projection.position == vec3f{11.0F, 29.5F, 19.0F});
    REQUIRE(projection.height == 28.0F);
}

TEST_CASE(
    "blob anchor uses full shown rotation and scale", "[world][blob-shadow]"
) {
    const blob_shadow_component blob{
        .anchor = {1.0F, 2.0F, 3.0F},
        .height = 10.0F,
    };
    transform shown;
    shown.set_position({10.0F, 20.0F, 30.0F});
    shown.set_rotation_euler({0.0F, 0.0F, std::numbers::pi_v<float32> * 0.5F});
    shown.set_scale({2.0F, 3.0F, 4.0F});

    const auto projection = blob_projection_of(blob, shown.calc_matrix());

    REQUIRE(math::approx_equal(projection.position, vec3f{16.0F, 18.0F, 42.0F}));
    REQUIRE(math::approx_equal(projection.height, 30.0F));
    REQUIRE(blob.radius == 12.0F);
    REQUIRE(blob.fall == 48.0F);
}

TEST_CASE(
    "blob authored projection ignores supplied model bounds by default", "[world][blob-shadow]"
) {
    const blob_shadow_component blob{
        .anchor = {8.0F, 0.0F, 8.0F},
        .height = 40.0F,
    };
    const spatial::aabb model_bounds{{-100.0F, -200.0F, -300.0F}, {400.0F, 500.0F, 600.0F}};

    const auto projection = blob_projection_of(blob, transform{}.calc_matrix(), &model_bounds);

    REQUIRE(projection.position == vec3f{8.0F, 0.0F, 8.0F});
    REQUIRE(projection.height == 40.0F);
}

TEST_CASE(
    "blob model opt in uses own shown bounds with transformed offset", "[world][blob-shadow]"
) {
    const blob_shadow_component blob{
        .anchor           = {1.0F, 2.0F, 3.0F},
        .height           = 999.0F,
        .use_model_bounds = true,
    };
    transform shown;
    shown.set_position({100.0F, 200.0F, 300.0F});
    shown.set_rotation_euler({0.0F, 0.0F, std::numbers::pi_v<float32> * 0.5F});
    shown.set_scale({2.0F, 3.0F, 4.0F});
    const spatial::aabb own_bounds{{10.0F, 20.0F, 30.0F}, {50.0F, 80.0F, 90.0F}};

    const auto projection = blob_projection_of(blob, shown.calc_matrix(), &own_bounds);

    REQUIRE(math::approx_equal(projection.position, vec3f{36.0F, 18.0F, 72.0F}));
    REQUIRE(projection.height == 60.0F);
}

TEST_CASE(
    "blob model opt in without own model falls back to authored shape", "[world][blob-shadow]"
) {
    const blob_shadow_component blob{
        .anchor           = {3.0F, -2.0F, 7.0F},
        .height           = 16.0F,
        .use_model_bounds = true,
    };

    const auto projection = blob_projection_of(blob, transform{}.calc_matrix());

    REQUIRE(projection.position == blob.anchor);
    REQUIRE(projection.height == 16.0F);
}

TEST_CASE(
    "blob authored height handles reflected and collapsed axes", "[world][blob-shadow]"
) {
    const blob_shadow_component blob{.height = 8.0F};
    transform shown;
    shown.set_scale({1.0F, -2.0F, 1.0F});
    REQUIRE(blob_projection_of(blob, shown.calc_matrix()).height == 16.0F);

    shown.set_scale({1.0F, 0.0F, 1.0F});
    REQUIRE(blob_projection_of(blob, shown.calc_matrix()).height == 0.0F);

    const blob_shadow_component negative{.height = -8.0F};
    REQUIRE(blob_projection_of(negative, transform{}.calc_matrix()).height == 0.0F);
}
