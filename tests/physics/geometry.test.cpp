#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.physics;

using namespace vw;

TEST_CASE("two boxes overlap when no axis keeps them apart, turned or not", "[physics][geometry]") {
    const physics::oriented_box still{.center = {0.0F, 0.0F, 0.0F}, .half = {1.0F, 1.0F, 1.0F}};

    physics::oriented_box beside = still;
    beside.center             = {2.5F, 0.0F, 0.0F};
    REQUIRE_FALSE(physics::boxes_overlap(still, beside));
    beside.center = {1.9F, 0.0F, 0.0F};
    REQUIRE(physics::boxes_overlap(still, beside));

    const float32 diagonal = std::sqrt(0.5F);
    physics::oriented_box turned_box{
        .center = {2.3F, 0.0F, 0.0F},
        .axes   = {vec3f{diagonal, diagonal, 0.0F}, vec3f{-diagonal, diagonal, 0.0F}, vec3f{0.0F, 0.0F, 1.0F}},
        .half   = {1.0F, 1.0F, 1.0F},
    };
    REQUIRE(physics::boxes_overlap(still, turned_box));
    turned_box.center = {2.5F, 0.0F, 0.0F};
    REQUIRE_FALSE(physics::boxes_overlap(still, turned_box));

    turned_box.center = {1.6F, 1.6F, 0.0F};
    REQUIRE(physics::boxes_overlap(still, turned_box));
    turned_box.center = {1.8F, 1.8F, 0.0F};
    REQUIRE_FALSE(physics::boxes_overlap(still, turned_box));

    REQUIRE(physics::closest_point(still, {5.0F, 0.5F, -9.0F}).x == 1.0F);
    REQUIRE(physics::closest_point(still, {5.0F, 0.5F, -9.0F}).z == -1.0F);
    REQUIRE(physics::box_entry(still, {-5.0F, 0.0F, 0.0F}, {5.0F, 0.0F, 0.0F}) == Catch::Approx(4.0F));
    REQUIRE_FALSE(physics::box_entry(still, {-5.0F, 3.0F, 0.0F}, {5.0F, 3.0F, 0.0F}).has_value());
    REQUIRE_FALSE(physics::box_entry(still, {-5.0F, 0.0F, 0.0F}, {-2.0F, 0.0F, 0.0F}).has_value());
}

TEST_CASE("a box has its eight corners at the ends of its half sizes", "[physics][geometry]") {
    const float32 diagonal = std::sqrt(0.5F);
    const physics::oriented_box turned{
        .center = {10.0F, 0.0F, 0.0F},
        .axes   = {vec3f{diagonal, diagonal, 0.0F}, vec3f{-diagonal, diagonal, 0.0F}, vec3f{0.0F, 0.0F, 1.0F}},
        .half   = {1.0F, 2.0F, 3.0F},
    };
    const auto corners = physics::corners_of(turned);
    vec3f sum{0.0F, 0.0F, 0.0F};
    for (const vec3f& corner : corners) {
        sum = sum + corner;
        CHECK(math::length(corner - turned.center) == Catch::Approx(std::sqrt(14.0F)));
    }
    CHECK(sum.x / 8.0F == Catch::Approx(10.0F));
    CHECK(physics::grown(turned, 0.5F).half.z == 3.5F);
    const vec3f low_corner = physics::box_placing(turned) * vec3f{0.0F, 0.0F, 0.0F};
    CHECK(std::ranges::any_of(corners, [&](const vec3f& corner) { return math::length(corner - low_corner) < 1.0e-4F; }));
}
