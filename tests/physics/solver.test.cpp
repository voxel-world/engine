#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world;

using namespace vw;
using Catch::Approx;

namespace {

constexpr float32 step_seconds      = 1.0F / 60.0F;
constexpr physics::layer_mask items = 1U << 2;
const vec3f pull{0.0F, -300.0F, 0.0F};

struct ground final : physics::voxel_field {
    std::set<std::array<int32, 3>> solid_cells;
    int32 floor_top    = 0;
    int32 loaded_reach = 1000;
    uint64 edits       = 0;

    [[nodiscard]] auto cell_units() const -> float32 override {
        return 16.0F;
    }

    [[nodiscard]] auto read(
        const physics::cell_box& region, std::span<uint8> solid
    ) const -> bool override {
        if (std::abs(region.low.x) > loaded_reach || std::abs(region.high.x) > loaded_reach) {
            return false;
        }
        for (int32 y = region.low.y; y <= region.high.y; ++y) {
            for (int32 z = region.low.z; z <= region.high.z; ++z) {
                for (int32 x = region.low.x; x <= region.high.x; ++x) {
                    solid[region.index_of({x, y, z})] =
                        y < floor_top || solid_cells.contains({x, y, z}) ? 1 : 0;
                }
            }
        }
        return true;
    }

    [[nodiscard]] auto revision() const -> uint64 override {
        return edits;
    }

    [[nodiscard]] auto changed_since(
        uint64 revision, const physics::cell_box&
    ) const -> bool override {
        return revision != edits;
    }
};

struct bench {
    ground field;
    physics::space bodies;
    physics::solver steps;

    auto drop(
        const vec3f& center, const vec3f& half, float32 mass = 1.0F
    ) -> physics::body_id {
        return bodies.add({
            .box           = {.center = center, .half = half},
            .layer         = items,
            .motion        = physics::body_motion::loose,
            .voxel         = {.mass = mass},
            .collides_with = items,
        });
    }

    auto run_for(
        float32 seconds
    ) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += step_seconds) {
            steps.step(bodies, &field, step_seconds, pull);
        }
    }

    [[nodiscard]] auto at(
        physics::body_id body
    ) const -> vec3f {
        return bodies.box_of(body).center;
    }
};

}  // namespace

TEST_CASE(
    "a dropped box lands on the floor, stays on it and falls asleep", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 60.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(2.0F);
    CHECK(b.at(crate).y == Approx(4.0F).margin(0.1F));
    CHECK(b.bodies.is_supported(crate));
    CHECK(b.bodies.is_asleep(crate));
    CHECK(b.at(crate).x == Approx(8.0F).margin(0.1F));
}

TEST_CASE(
    "a fast fall lands without bouncing up", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 200.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    float32 rise     = 0.0F;
    for (int32 tick = 0; tick < 120; ++tick) {
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        rise = std::max(rise, b.bodies.velocity_of(crate).y);
    }
    CHECK(rise < 1.0F);
    CHECK(b.at(crate).y == Approx(4.0F).margin(0.2F));
}

TEST_CASE(
    "three boxes stacked stay stacked and sleep", "[physics][solver]"
) {
    bench b;
    std::vector<physics::body_id> stack;
    for (int32 level = 0; level < 3; ++level) {
        stack.push_back(
            b.drop({8.0F, 4.05F + static_cast<float32>(level) * 8.1F, 8.0F}, {4.0F, 4.0F, 4.0F})
        );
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

TEST_CASE(
    "twenty boxes thrown at one spot settle into a heap and all fall asleep", "[physics][solver]"
) {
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
            const auto parting =
                physics::box_parted(b.bodies.box_of(heap[i]), b.bodies.box_of(heap[j]));
            CHECK((!parting || parting->depth < 1.0F));
        }
    }
}

TEST_CASE(
    "a box hanging past the edge of a ledge slides off it", "[physics][solver]"
) {
    bench b;
    b.field.floor_top   = -2;
    b.field.solid_cells = {{0, -2, 0}, {0, -1, 0}};
    const auto crate    = b.drop({17.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(2.0F);
    CHECK(b.at(crate).y < -20.0F);
}

TEST_CASE(
    "a box sliding along the floor comes to a stop", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.bodies.set_velocity(crate, {120.0F, 0.0F, 0.0F});
    b.run_for(3.0F);
    CHECK(b.bodies.velocity_of(crate).x == Approx(0.0F).margin(0.5F));
    CHECK(b.at(crate).x > 20.0F);
    CHECK(b.at(crate).x < 80.0F);
}

TEST_CASE(
    "a driven body walking into a box pushes it, and the box does not push back",
    "[physics][solver]"
) {
    bench b;
    const auto crate  = b.drop({40.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    const auto walker = b.bodies.add({
        .box    = {.center = {20.0F, 14.0F, 8.0F}, .half = {6.0F, 14.0F, 6.0F}},
        .layer  = items,
        .motion = physics::body_motion::driven,
    });
    b.run_for(1.5F);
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

TEST_CASE(
    "a sleeping heap wakes when something falls on it hard", "[physics][solver]"
) {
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

TEST_CASE(
    "a frozen body does not move, and one over unloaded ground waits", "[physics][solver]"
) {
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

TEST_CASE(
    "a heavy box on a light one is held up, the light one is not crushed into the floor",
    "[physics][solver]"
) {
    bench b;
    const auto light = b.drop({8.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F}, 0.05F);
    const auto heavy = b.drop({8.0F, 12.05F, 8.0F}, {4.0F, 4.0F, 4.0F}, 10.0F);
    b.run_for(3.0F);
    CHECK(b.at(light).y == Approx(4.0F).margin(0.5F));
    CHECK(b.at(heavy).y == Approx(12.0F).margin(0.8F));
}

TEST_CASE(
    "a box stood on its edge falls over onto a face and lies flat", "[physics][solver]"
) {
    bench b;
    const float32 tilt = math::radians(30.0F);
    const auto crate   = b.bodies.add({
          .box =
            {
                  .center = {8.0F, 8.0F, 8.0F},
                  .axes =
                    {vec3f{std::cos(tilt), std::sin(tilt), 0.0F},
                       vec3f{-std::sin(tilt), std::cos(tilt), 0.0F},
                       vec3f{0.0F, 0.0F, 1.0F}},
                  .half = {4.0F, 6.0F, 4.0F},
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

TEST_CASE(
    "a spinning box on the floor stops turning", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 4.0F, 8.0F}, {6.0F, 4.0F, 3.0F});
    b.bodies.set_spin(crate, {0.0F, 8.0F, 0.0F});
    b.run_for(4.0F);
    CHECK(math::length(b.bodies.spin_of(crate)) < 0.1F);
    CHECK(b.at(crate).y == Approx(4.0F).margin(0.2F));
}

TEST_CASE(
    "a bar hanging mostly past a ledge tips over the edge and falls", "[physics][solver]"
) {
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

TEST_CASE(
    "a box thrown spinning lands and comes to rest", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 60.0F, 8.0F}, {5.0F, 3.0F, 4.0F});
    b.bodies.set_velocity(crate, {40.0F, 30.0F, -20.0F});
    b.bodies.set_spin(crate, {6.0F, 3.0F, -5.0F});
    b.run_for(6.0F);
    CHECK(b.bodies.is_asleep(crate));
    CHECK(b.at(crate).y < 6.0F);
    CHECK(b.at(crate).y > 2.5F);
}

TEST_CASE(
    "a box thrown very fast at a one-voxel wall stops at it", "[physics][solver]"
) {
    for (const float32 speed : {500.0F, 2000.0F, 6000.0F}) {
        bench b;
        b.field.solid_cells = {{10, 0, 0}, {10, 1, 0}};
        const auto crate    = b.drop({40.0F, 6.0F, 8.0F}, {2.0F, 2.0F, 2.0F});
        b.bodies.set_velocity(crate, {speed, 0.0F, 0.0F});
        b.run_for(1.0F);
        INFO("speed " << speed);
        CHECK(b.at(crate).x < 160.0F);
    }
}

TEST_CASE(
    "a box thrown fast at a resting box pushes it instead of passing through", "[physics][solver]"
) {
    bench b;
    const auto resting = b.drop({200.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(1.0F);
    REQUIRE(b.bodies.is_asleep(resting));
    const auto thrown = b.drop({40.0F, 4.0F, 8.0F}, {3.0F, 3.0F, 3.0F});
    b.bodies.set_velocity(thrown, {1500.0F, 0.0F, 0.0F});
    b.run_for(2.0F);
    CHECK(b.at(thrown).x < b.at(resting).x);
    CHECK(b.at(resting).x > 200.5F);
}

TEST_CASE(
    "a box lying awake takes its touches from the last step and stays on the floor",
    "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 4.05F, 8.0F}, {4.0F, 4.0F, 4.0F});
    uint32 reused    = 0;
    for (int32 tick = 0; tick < 20; ++tick) {
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        reused += b.steps.report().reused;
    }
    REQUIRE_FALSE(b.bodies.is_asleep(crate));
    CHECK(reused > 10);
    CHECK(b.at(crate).y == Approx(4.0F).margin(0.1F));
    CHECK(b.at(crate).x == Approx(8.0F).margin(0.01F));
}

TEST_CASE(
    "a floor taken away under a box lying awake lets it fall", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 4.05F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(0.25F);
    REQUIRE_FALSE(b.bodies.is_asleep(crate));
    REQUIRE(b.steps.report().reused > 0);
    b.field.floor_top = -20;
    ++b.field.edits;
    b.run_for(0.3F);
    CHECK(b.at(crate).y < -5.0F);
}

TEST_CASE(
    "a fixed body set down against a box lying awake pushes it aside", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({8.0F, 4.05F, 8.0F}, {4.0F, 4.0F, 4.0F});
    const auto wall  = b.bodies.add({
         .box           = {.center = {200.0F, 8.0F, 8.0F}, .half = {2.0F, 8.0F, 8.0F}},
         .layer         = items,
         .collides_with = items,
    });
    b.run_for(0.25F);
    REQUIRE_FALSE(b.bodies.is_asleep(crate));
    REQUIRE(b.steps.report().reused > 0);
    b.bodies.place(wall, {.center = {13.0F, 8.0F, 8.0F}, .half = {2.0F, 8.0F, 8.0F}});
    b.run_for(0.25F);
    CHECK(b.at(crate).x < 7.2F);
}

TEST_CASE(
    "a driven body crossing a box faster than half of it in one step drives it ahead",
    "[physics][solver]"
) {
    bench b;
    const auto crate  = b.drop({40.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    const auto rusher = b.bodies.add({
        .box    = {.center = {29.0F, 14.0F, 8.0F}, .half = {6.0F, 14.0F, 6.0F}},
        .layer  = items,
        .motion = physics::body_motion::driven,
    });
    b.run_for(0.5F);
    const vec3f dash{600.0F, 0.0F, 0.0F};
    for (int32 tick = 0; tick < 6; ++tick) {
        auto moved   = b.bodies.box_of(rusher);
        moved.center = moved.center + dash * step_seconds;
        b.bodies.place(rusher, moved);
        b.bodies.set_velocity(rusher, dash);
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
    }
    CHECK(b.at(crate).x > b.at(rusher).x);
    CHECK(b.bodies.velocity_of(crate).x > 100.0F);
}

TEST_CASE(
    "a thing pressed against a wall by a body walking into it lies still", "[physics][solver]"
) {
    for (const float32 press : {1.0F, 3.0F}) {
        bench b;
        b.field.solid_cells = {{2, 0, 0}, {2, 1, 0}};
        const auto crate    = b.drop({28.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
        const auto walker   = b.bodies.add({
              .box    = {.center = {18.0F + press, 14.0F, 8.0F}, .half = {6.0F, 14.0F, 6.0F}},
              .layer  = items,
              .motion = physics::body_motion::driven,
        });
        b.bodies.set_velocity(walker, {5.0F, 0.0F, 0.0F});
        float32 fastest = 0.0F;
        float32 low     = 1.0e9F;
        float32 high    = -1.0e9F;
        for (int32 tick = 0; tick < 240; ++tick) {
            b.steps.step(b.bodies, &b.field, step_seconds, pull);
            fastest = std::max(fastest, math::length(b.bodies.velocity_of(crate)));
            low     = std::min(low, b.at(crate).x);
            high    = std::max(high, b.at(crate).x);
        }
        INFO("pressed by " << press);
        CHECK(fastest < 2.0F);
        CHECK(high - low < 0.1F);
    }
}

TEST_CASE(
    "things leaning into a body that stands still fall asleep, and wake when it walks off",
    "[physics][solver]"
) {
    for (const auto motion : {physics::body_motion::driven, physics::body_motion::walker}) {
        bench b;
        const auto leaning = b.drop({10.5F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
        const auto beside  = b.drop({19.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
        const auto stands  = b.bodies.add({
             .box    = {.center = {0.0F, 14.0F, 8.0F}, .half = {8.0F, 14.0F, 6.0F}},
             .layer  = items,
             .motion = motion,
        });
        b.run_for(2.0F);
        std::vector<physics::body_contact> touched;
        static_cast<void>(b.bodies.touching(nullptr, leaning, items, touched));
        INFO("walker " << (motion == physics::body_motion::walker));
        REQUIRE(touched.size() >= 1);
        CHECK(touched.front().manifold.deepest() > b.steps.tuning().sleep_depth);
        CHECK(b.bodies.is_asleep(leaning));
        CHECK(b.bodies.is_asleep(beside));

        b.bodies.set_velocity(stands, {20.0F, 0.0F, 0.0F});
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        CHECK_FALSE(b.bodies.is_asleep(leaning));
    }
}

TEST_CASE(
    "things knocked about in a heap neither leap up nor spin wildly", "[physics][solver]"
) {
    bench b;
    std::mt19937 dice{3U};
    std::uniform_real_distribution<float32> spread{-6.0F, 6.0F};
    std::vector<physics::body_id> heap;
    for (int32 index = 0; index < 30; ++index) {
        const auto one = b.drop(
            {8.0F + spread(dice), 30.0F + static_cast<float32>(index) * 3.0F, 8.0F + spread(dice)},
            {3.0F + spread(dice) * 0.2F, 2.0F, 3.0F}
        );
        b.bodies.set_velocity(one, {spread(dice) * 8.0F, 0.0F, spread(dice) * 8.0F});
        heap.push_back(one);
    }
    float32 rise = 0.0F;
    float32 spin = 0.0F;
    for (int32 tick = 0; tick < 600; ++tick) {
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        for (const auto one : heap) {
            rise = std::max(rise, b.bodies.velocity_of(one).y);
            spin = std::max(spin, math::length(b.bodies.spin_of(one)));
        }
    }
    CHECK(rise <= b.steps.tuning().most_rise_speed + 0.01F);
    CHECK(spin <= b.steps.tuning().most_spin + 0.01F);
    CHECK(b.steps.report().awake == 0);
}

TEST_CASE(
    "a heap that has settled stops creeping and falls asleep", "[physics][solver]"
) {
    constexpr float32 creep_per_tick = 5.0F / 120.0F;
    bench b;
    std::mt19937 dice{9U};
    std::uniform_real_distribution<float32> jitter{-0.5F, 0.5F};
    std::vector<physics::body_id> heap;
    for (int32 layer = 0; layer < 4; ++layer) {
        const int32 side      = 6 - layer;
        const float32 centred = static_cast<float32>(side - 1) * 0.5F;
        for (int32 across = 0; across < side; ++across) {
            for (int32 deep = 0; deep < side; ++deep) {
                heap.push_back(b.drop(
                    {((static_cast<float32>(across) - centred) * 6.2F) + jitter(dice),
                     2.0F + (static_cast<float32>(layer) * 4.0F),
                     ((static_cast<float32>(deep) - centred) * 6.2F) + jitter(dice)},
                    {3.0F, 2.0F, 3.0F}
                ));
            }
        }
    }
    const auto step = [&] { b.steps.step(b.bodies, &b.field, step_seconds, pull); };
    step();
    for (int32 tick = 0; tick < 60 && b.steps.report().awake > 0; ++tick) {
        step();
    }
    REQUIRE(b.steps.report().awake == 0);

    std::vector<vec3f> before;
    for (const auto one : heap) {
        before.push_back(b.at(one));
    }
    float32 most_crept = 0.0F;
    uint32 most_awake  = 0;
    for (int32 tick = 0; tick < 30; ++tick) {
        step();
        float32 crept = 0.0F;
        for (std::size_t index = 0; index < heap.size(); ++index) {
            crept += math::length(b.at(heap[index]) - before[index]);
            before[index] = b.at(heap[index]);
        }
        most_crept = std::max(most_crept, crept);
        most_awake = std::max(most_awake, b.steps.report().awake);
    }
    CHECK(most_crept < creep_per_tick);
    CHECK(most_awake == 0);
}

TEST_CASE(
    "things in a row fall asleep away from one that keeps moving, and stay where they lay",
    "[physics][solver]"
) {
    bench b;
    std::vector<physics::body_id> row;
    for (int32 index = 0; index < 6; ++index) {
        row.push_back(
            b.drop({8.0F + static_cast<float32>(index) * 8.1F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F})
        );
    }
    b.run_for(1.0F);
    std::vector<vec3f> lay;
    for (const auto one : row) {
        lay.push_back(b.at(one));
    }

    uint32 woken = 0;
    for (int32 tick = 0; tick < 180; ++tick) {
        const float32 way = (tick / 15) % 2 == 0 ? 20.0F : -20.0F;
        b.bodies.wake(row.front());
        b.bodies.set_velocity(row.front(), {0.0F, b.bodies.velocity_of(row.front()).y, way});
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
        if (tick >= 120) {
            woken += b.steps.report().woken;
        }
    }
    CHECK_FALSE(b.bodies.is_asleep(row[0]));
    CHECK_FALSE(b.bodies.is_asleep(row[1]));
    for (std::size_t index = 3; index < row.size(); ++index) {
        INFO("thing " << index);
        CHECK(b.bodies.is_asleep(row[index]));
        CHECK(math::length(b.at(row[index]) - lay[index]) < 0.2F);
    }
    CHECK(b.steps.report().awake <= 3);
    CHECK(woken <= 2);
}

TEST_CASE(
    "a thing lying on a sleeping one falls when the one below is knocked out from under it",
    "[physics][solver]"
) {
    bench b;
    const auto low = b.drop({8.0F, 4.0F, 8.0F}, {4.0F, 4.0F, 4.0F});
    const auto top = b.drop({8.0F, 12.05F, 8.0F}, {4.0F, 4.0F, 4.0F});
    b.run_for(1.0F);
    REQUIRE(b.bodies.is_asleep(low));
    REQUIRE(b.bodies.is_asleep(top));

    b.bodies.wake(low);
    b.bodies.set_velocity(low, {200.0F, 0.0F, 0.0F});
    b.run_for(2.0F);
    CHECK(b.at(low).x > 30.0F);
    CHECK(b.at(top).y == Approx(4.0F).margin(0.3F));
    CHECK(b.bodies.is_asleep(top));
}

TEST_CASE(
    "a thing riding on a moving one stays awake and rides along", "[physics][solver]"
) {
    bench b;
    const auto low = b.drop({8.0F, 4.0F, 8.0F}, {8.0F, 4.0F, 8.0F}, 5.0F);
    const auto top = b.drop({8.0F, 12.05F, 8.0F}, {3.0F, 4.0F, 3.0F});
    b.run_for(1.0F);
    REQUIRE(b.bodies.is_asleep(top));

    const vec3f carried{10.0F, 0.0F, 0.0F};
    for (int32 tick = 0; tick < 120; ++tick) {
        b.bodies.wake(low);
        b.bodies.set_velocity(low, {carried.x, b.bodies.velocity_of(low).y, 0.0F});
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
    }
    CHECK_FALSE(b.bodies.is_asleep(top));
    CHECK(b.at(top).x - b.at(low).x == Approx(0.0F).margin(2.0F));
    CHECK(b.at(top).y == Approx(12.0F).margin(0.3F));
}

TEST_CASE(
    "a turning driven bar sweeps a lying box along with its tip", "[physics][solver]"
) {
    bench b;
    const auto crate = b.drop({30.0F, 3.0F, 8.0F}, {3.0F, 3.0F, 3.0F});
    b.run_for(0.5F);
    REQUIRE(b.bodies.is_asleep(crate));

    const float32 length = 36.0F;
    const auto bar       = b.bodies.add({
              .box =
            {.center = {8.0F + length * 0.5F, 3.0F, 8.0F - 12.0F},
                   .half   = {length * 0.5F, 1.0F, 1.0F}},
              .layer  = items,
              .motion = physics::body_motion::driven,
    });
    const vec3f pivot{8.0F, 3.0F, -4.0F};
    const float32 turn_rate = 4.0F;
    for (int32 tick = 0; tick < 30; ++tick) {
        const float32 angle = turn_rate * step_seconds * static_cast<float32>(tick + 1);
        const vec3f along{std::cos(angle), 0.0F, std::sin(angle)};
        physics::oriented_box placed{
            .center = pivot + along * (length * 0.5F),
            .axes   = {along, vec3f{0.0F, 1.0F, 0.0F}, math::cross(along, vec3f{0.0F, 1.0F, 0.0F})},
            .half   = {length * 0.5F, 1.0F, 1.0F},
        };
        const physics::oriented_box before = b.bodies.box_of(bar);
        b.bodies.place(bar, placed);
        b.bodies.set_velocity(bar, (placed.center - before.center) / step_seconds);
        b.bodies.set_spin(bar, {0.0F, -turn_rate, 0.0F});
        b.steps.step(b.bodies, &b.field, step_seconds, pull);
    }
    CHECK(math::length(b.at(crate) - vec3f{30.0F, 3.0F, 8.0F}) > 5.0F);
    CHECK(b.at(crate).z > 12.0F);
}

TEST_CASE(
    "the spin between two poses turns the first into the second", "[physics][geometry]"
) {
    const float32 angle = 0.3F;
    const std::array<vec3f, 3> before{
        vec3f{1.0F, 0.0F, 0.0F}, vec3f{0.0F, 1.0F, 0.0F}, vec3f{0.0F, 0.0F, 1.0F}
    };
    const std::array<vec3f, 3> after{
        vec3f{std::cos(angle), std::sin(angle), 0.0F},
        vec3f{-std::sin(angle), std::cos(angle), 0.0F},
        vec3f{0.0F, 0.0F, 1.0F}
    };
    const vec3f spin = physics::spin_between(before, after, 0.5F);
    CHECK(spin.z == Approx(0.6F).margin(1.0e-4F));
    CHECK(std::abs(spin.x) < 1.0e-4F);
    const auto turned = physics::turned_by(before, spin, 0.5F);
    CHECK(math::length(turned[0] - after[0]) < 1.0e-4F);
}

TEST_CASE(
    "solver cost on heaps", "[.physics_measure]"
) {
    for (const int32 count : {20, 100, 300}) {
        bench b;
        std::mt19937 dice{9U};
        std::uniform_real_distribution<float32> spread{-40.0F, 40.0F};
        for (int32 index = 0; index < count; ++index) {
            static_cast<void>(b.drop(
                {spread(dice), 10.0F + static_cast<float32>(index % 20) * 10.0F, spread(dice)},
                {3.0F, 2.0F, 3.0F}
            ));
        }
        using clock     = std::chrono::steady_clock;
        float64 busiest = 0.0;
        float64 moving  = 0.0;
        int32 steps     = 0;
        while (steps < 1800) {
            const auto start = clock::now();
            b.steps.step(b.bodies, &b.field, step_seconds, pull);
            const float64 took =
                std::chrono::duration<float64, std::milli>(clock::now() - start).count();
            busiest = std::max(busiest, took);
            moving += took;
            ++steps;
        }
        const auto start = clock::now();
        for (int32 index = 0; index < 60; ++index) {
            b.steps.step(b.bodies, &b.field, step_seconds, pull);
        }
        const float64 resting =
            std::chrono::duration<float64, std::milli>(clock::now() - start).count() / 60.0;
        std::cout << count << " boxes: mean " << moving / steps << " ms, worst " << busiest
                  << " ms, asleep " << b.steps.report().asleep << ", resting step " << resting
                  << " ms\n";
    }
}
