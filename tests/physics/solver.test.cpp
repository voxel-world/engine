#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.physics;

using namespace vw;
using Catch::Approx;

namespace {

constexpr float32 step_seconds = 1.0F / 60.0F;
constexpr physics::layer_mask items = 1U << 2;
const vec3f pull{0.0F, -300.0F, 0.0F};

struct ground final : physics::voxel_field {
    std::set<std::array<int32, 3>> solid_cells;
    int32 floor_top    = 0;
    int32 loaded_reach = 1000;

    [[nodiscard]] auto cell_units() const -> float32 override {
        return 16.0F;
    }

    [[nodiscard]] auto read(const physics::cell_box& region, std::span<uint8> solid) const -> bool override {
        if (std::abs(region.low.x) > loaded_reach || std::abs(region.high.x) > loaded_reach) {
            return false;
        }
        for (int32 y = region.low.y; y <= region.high.y; ++y) {
            for (int32 z = region.low.z; z <= region.high.z; ++z) {
                for (int32 x = region.low.x; x <= region.high.x; ++x) {
                    solid[region.index_of({x, y, z})] = y < floor_top || solid_cells.contains({x, y, z}) ? 1 : 0;
                }
            }
        }
        return true;
    }
};

struct bench {
    ground field;
    physics::space bodies;
    physics::solver steps;

    auto drop(const vec3f& center, const vec3f& half, float32 mass = 1.0F) -> physics::body_id {
        return bodies.add({
            .box           = {.center = center, .half = half},
            .layer         = items,
            .motion        = physics::body_motion::loose,
            .matter        = {.mass = mass},
            .collides_with = items,
        });
    }

    auto run_for(float32 seconds) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += step_seconds) {
            steps.step(bodies, &field, step_seconds, pull);
        }
    }

    [[nodiscard]] auto at(physics::body_id body) const -> vec3f {
        return bodies.box_of(body).center;
    }
};

}  // namespace

// см. docs/physics-plan.md#3-решатель-без-вращения
TEST_CASE("a dropped box lands on the floor, stays on it and falls asleep", "[physics][solver]") {
    bench b;
    const auto crate = b.drop({8.0F, 60.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(2.0F);
    CHECK(b.at(crate).y == Approx(4.0F).margin(0.1F));
    CHECK(b.bodies.is_supported(crate));
    CHECK(b.bodies.is_asleep(crate));
    CHECK(b.at(crate).x == Approx(8.0F).margin(0.01F));
}

TEST_CASE("a fast fall bounces a little before it settles", "[physics][solver]") {
    bench b;
    const auto crate = b.drop({8.0F, 200.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    bool rose = false;
    for (int32 tick = 0; tick < 120; ++tick) {
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        rose = rose || b.bodies.velocity_of(crate).y > 1.0F;
    }
    CHECK(rose);
}

TEST_CASE("three boxes stacked stay stacked and sleep", "[physics][solver]") {
    bench b;
    std::vector<physics::body_id> stack;
    for (int32 level = 0; level < 3; ++level) {
        stack.push_back(b.drop({8.0F, 4.05F + static_cast<float32>(level) * 8.1F, 8.0F}, {4.0F, 4.0F, 4.0F}));
    }
    b.run_for(3.0F);
    for (int32 level = 0; level < 3; ++level) {
        const vec3f at = b.at(stack[static_cast<std::size_t>(level)]);
        CHECK(at.x == Approx(8.0F).margin(0.2F));
        CHECK(at.z == Approx(8.0F).margin(0.2F));
        CHECK(at.y == Approx(4.0F + static_cast<float32>(level) * 8.0F).margin(0.3F));
        CHECK(b.bodies.is_asleep(stack[static_cast<std::size_t>(level)]));
    }
}

TEST_CASE("twenty boxes thrown at one spot settle into a heap and all fall asleep", "[physics][solver]") {
    bench b;
    std::mt19937 dice{5U};
    std::uniform_real_distribution<float32> jitter{-3.0F, 3.0F};
    std::vector<physics::body_id> heap;
    for (int32 index = 0; index < 20; ++index) {
        const auto one = b.drop(
            {8.0F + jitter(dice), 20.0F + static_cast<float32>(index) * 9.0F, 8.0F + jitter(dice)},
            {3.0F + jitter(dice) * 0.3F, 2.0F, 3.0F}
        );
        b.bodies.set_velocity(one, {jitter(dice) * 10.0F, 0.0F, jitter(dice) * 10.0F});
        heap.push_back(one);
    }
    b.run_for(10.0F);
    for (const auto one : heap) {
        INFO(one.index);
        CHECK(b.bodies.is_asleep(one));
        CHECK(b.at(one).y - b.bodies.box_of(one).half.y > -0.5F);
    }
    for (std::size_t i = 0; i < heap.size(); ++i) {
        for (std::size_t j = i + 1; j < heap.size(); ++j) {
            const auto parting = physics::box_parted(b.bodies.box_of(heap[i]), b.bodies.box_of(heap[j]));
            CHECK((!parting || parting->depth < 1.0F));
        }
    }
}

TEST_CASE("a box hanging past the edge of a ledge slides off it", "[physics][solver]") {
    bench b;
    b.field.floor_top   = -2;
    b.field.solid_cells = {{0, -2, 0}, {0, -1, 0}};
    const auto crate    = b.drop({17.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(2.0F);
    CHECK(b.at(crate).y < -20.0F);
}

TEST_CASE("a box sliding along the floor comes to a stop", "[physics][solver]") {
    bench b;
    const auto crate = b.drop({8.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.bodies.set_velocity(crate, {120.0F, 0.0F, 0.0F});
    b.run_for(3.0F);
    CHECK(b.bodies.velocity_of(crate).x == Approx(0.0F).margin(0.5F));
    CHECK(b.at(crate).x > 20.0F);
    CHECK(b.at(crate).x < 80.0F);
}

TEST_CASE("a driven body walking into a box pushes it, and the box does not push back", "[physics][solver]") {
    bench b;
    const auto crate  = b.drop({40.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    const auto walker = b.bodies.add({
        .box    = {.center = {20.0F, 14.0F, 8.0F}, .half = {6.0F, 14.0F, 6.0F}},
        .layer  = items,
        .motion = physics::body_motion::driven,
    });
    b.run_for(0.5F);
    REQUIRE(b.bodies.is_asleep(crate));

    const vec3f stride{100.0F, 0.0F, 0.0F};
    for (int32 tick = 0; tick < 30; ++tick) {
        auto moved   = b.bodies.box_of(walker);
        moved.center = moved.center + stride * step_seconds;
        b.bodies.place(walker, moved);
        b.bodies.set_velocity(walker, stride);
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
    }
    CHECK(b.at(walker).x == Approx(70.0F).margin(0.1F));
    CHECK(b.at(crate).x - 4.0F > b.at(walker).x + 6.0F - 1.5F);
}

TEST_CASE("a sleeping heap wakes when something falls on it hard", "[physics][solver]") {
    bench b;
    const auto low = b.drop({8.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(1.0F);
    REQUIRE(b.bodies.is_asleep(low));
    const auto falling = b.drop({8.0F, 120.0F, 8.0F}, {4.0F, 4.0F, 4.0F}, 5.0F);
    bool woke          = false;
    for (int32 tick = 0; tick < 90 && !woke; ++tick) {
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        woke = !b.bodies.is_asleep(low);
    }
    CHECK(woke);
    b.run_for(3.0F);
    CHECK(b.at(falling).y > b.at(low).y + 7.0F);
}

TEST_CASE("a frozen body does not move, and one over unloaded ground waits", "[physics][solver]") {
    bench b;
    const auto frozen = b.drop({8.0F, 60.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.bodies.set_frozen(frozen, true);
    b.field.loaded_reach = 10;
    const auto far       = b.drop({800.0F, 60.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(1.0F);
    CHECK(b.at(frozen).y == 60.0F);
    CHECK(b.at(far).y == Approx(60.0F).margin(0.1F));
    CHECK(b.steps.report().frozen == 1);
    CHECK(b.steps.report().unloaded == 1);
}

TEST_CASE("a heavy box on a light one is held up, the light one is not crushed into the floor", "[physics][solver]") {
    bench b;
    const auto light = b.drop({8.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F}, 0.05F);
    const auto heavy = b.drop({8.0F, 12.05F, 8.0F}, {4.0F, 4.0F, 4.0F}, 10.0F);
    b.run_for(3.0F);
    CHECK(b.at(light).y == Approx(4.0F).margin(0.5F));
    CHECK(b.at(heavy).y == Approx(12.0F).margin(0.8F));
}

// см. docs/physics-plan.md#4-вращение
TEST_CASE("a box stood on its edge falls over onto a face and lies flat", "[physics][solver]") {
    bench b;
    const float32 tilt = math::radians(30.0F);
    const auto crate   = b.bodies.add({
        .box =
            {
                .center = {8.0F, 8.0F, 8.0F},
                .axes   = {vec3f{std::cos(tilt), std::sin(tilt), 0.0F}, vec3f{-std::sin(tilt), std::cos(tilt), 0.0F},
                           vec3f{0.0F, 0.0F, 1.0F}},
                .half   = {4.0F, 6.0F, 4.0F},
            },
        .layer         = items,
        .motion        = physics::body_motion::loose,
        .collides_with = items,
    });
    b.run_for(4.0F);
    const auto& box = b.bodies.box_of(crate);
    float32 upright = 0.0F;
    float32 resting = 0.0F;
    for (std::size_t index = 0; index < 3; ++index) {
        const float32 along = std::abs(box.axes[index].y);
        if (along > upright) {
            upright = along;
            resting = index == 0 ? box.half.x : index == 1 ? box.half.y : box.half.z;
        }
    }
    CHECK(upright > 0.99F);
    CHECK(box.center.y == Approx(resting).margin(0.2F));
    CHECK(b.bodies.is_asleep(crate));
}

TEST_CASE("a spinning box on the floor stops turning", "[physics][solver]") {
    bench b;
    const auto crate = b.drop({8.0F, 4.0F, 8.0F}, {6.0F, 4.0F, 3.0F});
    b.bodies.set_spin(crate, {0.0F, 8.0F, 0.0F});
    b.run_for(4.0F);
    CHECK(math::length(b.bodies.spin_of(crate)) < 0.1F);
    CHECK(b.at(crate).y == Approx(4.0F).margin(0.2F));
}

TEST_CASE("a bar hanging mostly past a ledge tips over the edge and falls", "[physics][solver]") {
    bench b;
    b.field.floor_top   = -4;
    b.field.solid_cells = {{0, -4, 0}, {0, -3, 0}, {0, -2, 0}, {0, -1, 0}};
    const auto bar      = b.drop({22.0F, 2.0F, 8.0F}, {12.0F, 2.0F, 2.0F});
    bool tilted         = false;
    for (int32 tick = 0; tick < 240; ++tick) {
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        tilted = tilted || std::abs(b.bodies.box_of(bar).axes[0].y) > 0.2F;
    }
    CHECK(tilted);
    CHECK(b.at(bar).y < -30.0F);
}

TEST_CASE("a box thrown spinning lands and comes to rest", "[physics][solver]") {
    bench b;
    const auto crate = b.drop({8.0F, 60.0F, 8.0F}, {5.0F, 3.0F, 4.0F});
    b.bodies.set_velocity(crate, {40.0F, 30.0F, -20.0F});
    b.bodies.set_spin(crate, {6.0F, 3.0F, -5.0F});
    b.run_for(6.0F);
    CHECK(b.bodies.is_asleep(crate));
    CHECK(b.at(crate).y < 6.0F);
    CHECK(b.at(crate).y > 2.5F);
}

TEST_CASE("solver cost on heaps", "[.physics_measure]") {
    for (const int32 count : {20, 100, 300}) {
        bench b;
        std::mt19937 dice{9U};
        std::uniform_real_distribution<float32> spread{-40.0F, 40.0F};
        for (int32 index = 0; index < count; ++index) {
            static_cast<void>(b.drop(
                {spread(dice), 10.0F + static_cast<float32>(index % 20) * 10.0F, spread(dice)}, {3.0F, 2.0F, 3.0F}
            ));
        }
        using clock = std::chrono::steady_clock;
        float64 busiest = 0.0;
        float64 moving  = 0.0;
        int32 steps     = 0;
        while (steps < 1200) {
            const auto start = clock::now();
            b.steps.step(b.bodies, &b.field, step_seconds, pull);
            const float64 took = std::chrono::duration<float64, std::milli>(clock::now() - start).count();
            busiest = std::max(busiest, took);
            moving += took;
            ++steps;
        }
        const auto start = clock::now();
        for (int32 index = 0; index < 60; ++index) {
            b.steps.step(b.bodies, &b.field, step_seconds, pull);
        }
        const float64 resting = std::chrono::duration<float64, std::milli>(clock::now() - start).count() / 60.0;
        std::cout << count << " boxes: mean " << moving / steps << " ms, worst " << busiest << " ms, asleep "
                  << b.steps.report().asleep << ", resting step " << resting << " ms\n";
    }
}
