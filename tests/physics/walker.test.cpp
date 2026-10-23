#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.physics;

using namespace vw;
using Catch::Approx;

namespace {

constexpr float32 cell    = 16.0F;
constexpr float32 step_dt = 1.0F / 60.0F;

struct terrace final : physics::voxel_field {
    std::function<int32(int32)> top_at = [](int32) { return 0; };

    [[nodiscard]] auto cell_units() const -> float32 override {
        return cell;
    }

    [[nodiscard]] auto read(
        const physics::cell_box& region, std::span<uint8> solid
    ) const -> bool override {
        for (int32 y = region.low.y; y <= region.high.y; ++y) {
            for (int32 z = region.low.z; z <= region.high.z; ++z) {
                for (int32 x = region.low.x; x <= region.high.x; ++x) {
                    solid[region.index_of({x, y, z})] = y < top_at(x) ? 1 : 0;
                }
            }
        }
        return true;
    }
};

const physics::walker_box body{.extents = {24.0F, 80.0F, 24.0F}, .offset = {0.0F, 40.0F, 0.0F}};

auto gait(
    float32 hop
) -> physics::walker_gait {
    return {
        .leg_voxels      = 1.0F,
        .step_hop_voxels = hop,
        .rise_speed      = 250.0F,
        .sink_speed      = 200.0F,
        .move_speed      = 100.0F,
        .lead_voxels     = 1.0F,
    };
}

auto walk_for(
    const terrace& ground,
    const physics::walker_gait& legs,
    physics::walker_state& state,
    const vec3f& wish,
    int32 steps
) -> void {
    for (int32 step = 0; step < steps; ++step) {
        state.velocity.x = wish.x;
        state.velocity.z = wish.z;
        static_cast<void>(physics::walk(ground, body, legs, state, step_dt));
    }
}

}  // namespace

TEST_CASE(
    "a box sunk into the floor is pushed up onto it and stands", "[physics][walker]"
) {
    const terrace ground;
    vec3f velocity{0.0F, -50.0F, 0.0F};

    const auto slid =
        physics::slide_box(ground, {8.0F, 39.0F, 8.0F}, {12.0F, 40.0F, 12.0F}, velocity);

    REQUIRE(slid.centre.y == Approx(40.0F));
    REQUIRE(slid.grounded);
    REQUIRE(velocity.y == 0.0F);
}

TEST_CASE(
    "a box pressed into a wall is pushed back and loses its speed into it", "[physics][walker]"
) {
    terrace ground;
    ground.top_at = [](int32 x) { return x >= 2 ? 10 : 0; };
    vec3f velocity{50.0F, 0.0F, 30.0F};

    const auto slid =
        physics::slide_box(ground, {23.0F, 41.0F, 8.0F}, {12.0F, 40.0F, 12.0F}, velocity);

    REQUIRE(slid.centre.x == Approx(20.0F));
    REQUIRE_FALSE(slid.grounded);
    REQUIRE(velocity.x == 0.0F);
    REQUIRE(velocity.z == 30.0F);
}

TEST_CASE(
    "a walker on flat ground keeps its feet on it as it walks", "[physics][walker]"
) {
    const terrace ground;
    physics::walker_state state{.position = {8.0F, 0.0F, 8.0F}, .riding = true};

    walk_for(ground, gait(1.0F), state, {100.0F, 0.0F, 0.0F}, 60);

    REQUIRE(state.riding);
    REQUIRE(state.position.y == 0.0F);
    REQUIRE(state.position.x == Approx(108.0F).margin(0.01F));
}

TEST_CASE(
    "a walker rides up a step of one voxel and stands on it", "[physics][walker]"
) {
    terrace ground;
    ground.top_at = [](int32 x) { return x >= 4 ? 1 : 0; };
    physics::walker_state state{.position = {8.0F, 0.0F, 8.0F}, .riding = true};

    walk_for(ground, gait(1.0F), state, {100.0F, 0.0F, 0.0F}, 90);

    REQUIRE(state.riding);
    REQUIRE(state.position.y == Approx(cell));
    REQUIRE(state.position.x > 4.0F * cell);
}

TEST_CASE(
    "a walker that may not climb stops at a step", "[physics][walker]"
) {
    terrace ground;
    ground.top_at = [](int32 x) { return x >= 4 ? 1 : 0; };
    physics::walker_state state{.position = {8.0F, 0.0F, 8.0F}, .riding = true};

    walk_for(ground, gait(0.0F), state, {100.0F, 0.0F, 0.0F}, 90);

    REQUIRE(state.riding);
    REQUIRE(state.position.y == 0.0F);
    REQUIRE(state.position.x < 4.0F * cell);
}

TEST_CASE(
    "a walker in the air falls through its own speed and lands riding", "[physics][walker]"
) {
    const terrace ground;
    physics::walker_state state{.position = {8.0F, 32.0F, 8.0F}, .velocity = {0.0F, -100.0F, 0.0F}};

    for (int32 step = 0; step < 30 && !state.riding; ++step) {
        static_cast<void>(physics::walk(ground, body, gait(1.0F), state, step_dt));
    }

    REQUIRE(state.riding);
    REQUIRE(state.position.y == Approx(0.0F));
    REQUIRE(state.velocity.y == 0.0F);
}
