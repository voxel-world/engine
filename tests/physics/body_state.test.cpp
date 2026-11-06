#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.physics;

using namespace vw;

namespace {

auto sample_body_state() -> physics::body_state {
    return {
        .description =
            {
                .box =
                    {
                        .center = {-31.0F, 17.0F, 53.0F},
                        .axes   = physics::axes_of(math::euler_to_quat({0.2F, 0.4F, 0.1F})),
                        .half   = {2.0F, 3.0F, 4.0F},
                    },
                .layer         = 8U,
                .owner         = (uint64{19} << 32U) | 7U,
                .motion        = physics::body_motion::loose,
                .matter        = {.mass = 3.5F, .friction = 0.25F, .shoves = false},
                .collides_with = 13U,
                .still         = true,
            },
        .velocity      = {3.0F, -5.0F, 7.0F},
        .spin          = {0.1F, 0.2F, -0.3F},
        .still_seconds = 0.375F,
        .asleep        = true,
        .frozen        = true,
        .supported     = true,
    };
}

auto check_body_state(
    const physics::body_state& actual, const physics::body_state& expected
) -> void {
    CHECK(actual.description.box.center == expected.description.box.center);
    CHECK(actual.description.box.half == expected.description.box.half);
    CHECK(actual.description.box.axes == expected.description.box.axes);
    CHECK(actual.description.layer == expected.description.layer);
    CHECK(actual.description.owner == expected.description.owner);
    CHECK(actual.description.motion == expected.description.motion);
    CHECK(actual.description.matter.mass == expected.description.matter.mass);
    CHECK(actual.description.matter.friction == expected.description.matter.friction);
    CHECK(actual.description.matter.shoves == expected.description.matter.shoves);
    CHECK(actual.description.collides_with == expected.description.collides_with);
    CHECK(actual.description.still == expected.description.still);
    CHECK(actual.velocity == expected.velocity);
    CHECK(actual.spin == expected.spin);
    CHECK(actual.still_seconds == expected.still_seconds);
    CHECK(actual.asleep == expected.asleep);
    CHECK(actual.frozen == expected.frozen);
    CHECK(actual.supported == expected.supported);
}

}  // namespace

TEST_CASE(
    "physical body snapshots round trip every field into a fresh identity", "[physics][body_state]"
) {
    for (const auto motion :
         {physics::body_motion::fixed,
          physics::body_motion::driven,
          physics::body_motion::loose,
          physics::body_motion::walker}) {
        INFO("motion " << static_cast<uint32>(motion));
        physics::space space;
        auto expected               = sample_body_state();
        expected.description.motion = motion;
        REQUIRE(physics::valid_body_state(expected));
        const auto original = space.restore(expected);
        REQUIRE(original);
        const auto saved = space.capture(*original);
        REQUIRE(saved);
        check_body_state(*saved, expected);
        space.remove(*original);
        CHECK_FALSE(space.contains(*original));
        CHECK_FALSE(space.capture(*original));
        CHECK_FALSE(space.capture({}));
        const auto restored = space.restore(*saved);
        REQUIRE(restored);
        CHECK(*restored != *original);
        CHECK_FALSE(space.capture(*original));
        CHECK(space.body_count() == 1);
        const auto recaptured = space.capture(*restored);
        REQUIRE(recaptured);
        check_body_state(*recaptured, expected);
        space.set_velocity(*restored, {99.0F, 0.0F, 0.0F});
        CHECK(saved->velocity == expected.velocity);
    }
}

TEST_CASE(
    "invalid body snapshots reject restoration before mutating the space", "[physics][body_state]"
) {
    physics::space space;
    const auto valid    = sample_body_state();
    const auto existing = space.restore(valid);
    REQUIRE(existing);
    auto malformed         = valid;
    const float32 nan      = std::numeric_limits<float32>::quiet_NaN();
    const float32 infinity = std::numeric_limits<float32>::infinity();
    SECTION("nonfinite center") {
        malformed.description.box.center.x = nan;
    }
    SECTION("nonfinite extent") {
        malformed.description.box.half.y = nan;
    }
    SECTION("nonpositive extent") {
        malformed.description.box.half.z = 0.0F;
    }
    SECTION("nonunit axis") {
        malformed.description.box.axes[0] = {2.0F, 0.0F, 0.0F};
    }
    SECTION("nonorthogonal axes") {
        malformed.description.box.axes[1] = malformed.description.box.axes[0];
    }
    SECTION("nonfinite velocity") {
        malformed.velocity.x = nan;
    }
    SECTION("nonfinite spin") {
        malformed.spin.z = infinity;
    }
    SECTION("invalid motion") {
        malformed.description.motion = static_cast<physics::body_motion>(255);
    }
    SECTION("negative still time") {
        malformed.still_seconds = -0.01F;
    }
    SECTION("nonfinite still time") {
        malformed.still_seconds = nan;
    }
    SECTION("nonpositive mass") {
        malformed.description.matter.mass = 0.0F;
    }
    SECTION("nonfinite friction") {
        malformed.description.matter.friction = nan;
    }
    SECTION("out of range bounds") {
        malformed.description.box.center.x = 1.0e12F;
    }
    CHECK_FALSE(physics::valid_body_state(malformed));
    CHECK_FALSE(space.restore(malformed));
    CHECK(space.body_count() == 1);
    REQUIRE(space.contains(*existing));
    const auto unchanged = space.capture(*existing);
    REQUIRE(unchanged);
    check_body_state(*unchanged, valid);
}
