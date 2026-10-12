#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 side      = 64;
constexpr float32 gravity = -300.0F;
constexpr float32 tick    = 1.0F / 60.0F;

auto ground_chunk(world& w) -> std::shared_ptr<asset::chunk_volume> {
    auto model = w.resource<asset::model_registry>().create_unnamed(side, side, side);
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            model->set_voxel(x, 0, z, voxels::brown[4]);
        }
    }
    return std::make_shared<asset::chunk_volume>(model);
}

struct field {
    world w;
    world_grid grid{w};
    particle_pool pool{64};
    float32 floor_top;

    field() : floor_top(static_cast<float32>(grid.world_units_per_voxel())) {
        static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
        grid.register_column({0, 0}, {0});
    }

    auto run(float32 seconds) -> void {
        for (float32 passed = 0.0F; passed < seconds; passed += tick) {
            pool.step(tick, gravity, &grid);
        }
    }
};

}  // namespace

// см. docs/ENGINE.md#частицы
TEST_CASE("a particle falls, lands on the ground and goes to sleep there", "[world][particle]") {
    field stand;
    const auto debris = stand.pool.add_recipe({.seconds = 10.0F, .size = 4.0F});
    stand.pool.spawn(debris, {.position = {100.0F, 80.0F, 100.0F}, .velocity = {30.0F, 0.0F, 0.0F}});

    stand.pool.step(tick, gravity, &stand.grid);
    CHECK(stand.pool.velocity(0).y == Catch::Approx(gravity * tick));
    CHECK(stand.pool.position(0).x > 100.0F);
    CHECK_FALSE(stand.pool.is_asleep(0));

    stand.run(3.0F);
    REQUIRE(stand.pool.is_alive(0));
    CHECK(stand.pool.is_asleep(0));
    CHECK(stand.pool.position(0).y >= stand.floor_top + 2.0F);
    CHECK(stand.pool.position(0).y < stand.floor_top + 4.0F);
    CHECK(stand.pool.position(0).x > 100.0F);
    CHECK(stand.pool.stats().asleep == 1);

    const vec3f rested = stand.pool.position(0);
    stand.run(1.0F);
    CHECK(stand.pool.position(0).y == rested.y);
    CHECK(stand.pool.position(0).x == rested.x);
}

TEST_CASE("a particle that does not collide falls through the ground", "[world][particle]") {
    field stand;
    const auto dust = stand.pool.add_recipe({.seconds = 10.0F, .collides = false});
    stand.pool.spawn(dust, {.position = {100.0F, 40.0F, 100.0F}});
    stand.run(1.0F);
    CHECK(stand.pool.position(0).y < 0.0F);
    CHECK_FALSE(stand.pool.is_asleep(0));
}

TEST_CASE("a wall turns a particle back and the ground still catches it", "[world][particle]") {
    field stand;
    const int32 units = stand.grid.world_units_per_voxel();
    REQUIRE(stand.grid.fill_voxels({10, 1, 0}, {10, 8, 63}, voxels::gray[8]) > 0);
    const float32 wall = static_cast<float32>(10 * units);

    const auto debris = stand.pool.add_recipe({.seconds = 10.0F});
    stand.pool.spawn(debris, {.position = {wall - 20.0F, 60.0F, 200.0F}, .velocity = {200.0F, 0.0F, 0.0F}});
    stand.run(3.0F);
    CHECK(stand.pool.position(0).x <= wall - 0.5F);
    CHECK(stand.pool.is_asleep(0));
}

TEST_CASE("drag slows a particle and gravity can be scaled away", "[world][particle]") {
    particle_pool pool{8};
    const auto mote = pool.add_recipe({.seconds = 10.0F, .gravity_scale = 0.0F, .drag_per_second = 4.0F});
    pool.spawn(mote, {.velocity = {100.0F, 0.0F, 0.0F}});
    for (int32 step = 0; step < 60; ++step) {
        pool.step(tick, gravity, nullptr);
    }
    CHECK(pool.velocity(0).y == 0.0F);
    CHECK(pool.velocity(0).x < 5.0F);
    CHECK(pool.velocity(0).x > 0.0F);
    CHECK(pool.position(0).x < 30.0F);
}

TEST_CASE("a particle lives its seconds and shrinks over the last of them", "[world][particle]") {
    particle_pool pool{8};
    const auto spark = pool.add_recipe({
        .seconds = 1.0F, .fade_seconds = 0.5F, .size = 2.0F, .gravity_scale = 0.0F, .glow = 1.0F
    });
    pool.spawn(spark, {});
    CHECK(pool.shown_size(0) == 2.0F);
    CHECK(pool.glow(0) == 1.0F);

    pool.step(0.75F, gravity, nullptr);
    CHECK(pool.shown_size(0) == Catch::Approx(1.0F));
    CHECK(pool.stats().alive == 1);

    pool.step(0.3F, gravity, nullptr);
    CHECK_FALSE(pool.is_alive(0));
    CHECK(pool.stats().alive == 0);
}

TEST_CASE("a particle can grow over its life before it fades", "[world][particle]") {
    particle_pool pool{8};
    const auto puff = pool.add_recipe({
        .seconds = 2.0F, .fade_seconds = 0.5F, .size = 1.0F, .gravity_scale = 0.0F, .size_at_end = 5.0F
    });
    pool.spawn(puff, {});
    CHECK(pool.shown_size(0) == 1.0F);
    pool.step(1.0F, gravity, nullptr);
    CHECK(pool.shown_size(0) == Catch::Approx(3.0F));
    pool.step(0.75F, gravity, nullptr);
    CHECK(pool.shown_size(0) == Catch::Approx(4.5F * 0.5F));
}

TEST_CASE("a spinning particle circles its anchor, widens and keeps rising", "[world][particle]") {
    particle_pool pool{8};
    const auto whirl = pool.add_recipe({
        .seconds = 10.0F, .gravity_scale = 0.0F, .collides = false, .spin_degrees_per_second = 90.0F,
        .widen_per_second = 2.0F,
    });
    const vec3f anchor{50.0F, 0.0F, -20.0F};
    pool.spawn(whirl, {.position = anchor + vec3f{10.0F, 0.0F, 0.0F}, .velocity = {0.0F, 30.0F, 0.0F}, .anchor = anchor});
    for (int32 step = 0; step < 60; ++step) {
        pool.step(tick, gravity, nullptr);
    }
    const vec3f out = pool.position(0) - anchor;
    CHECK(out.y == Catch::Approx(30.0F).margin(0.01F));
    CHECK(std::sqrt((out.x * out.x) + (out.z * out.z)) == Catch::Approx(12.0F).margin(0.01F));
    CHECK(out.x == Catch::Approx(0.0F).margin(0.05F));
    CHECK(std::abs(out.z) == Catch::Approx(12.0F).margin(0.05F));
}

TEST_CASE("a full pool gives the oldest slot to the newest particle", "[world][particle]") {
    particle_pool pool{4};
    const auto debris = pool.add_recipe({.seconds = 10.0F, .gravity_scale = 0.0F});
    for (int32 index = 0; index < 6; ++index) {
        pool.spawn(debris, {.position = {static_cast<float32>(index), 0.0F, 0.0F}});
    }
    CHECK(pool.stats().alive == 4);
    CHECK(pool.stats().capacity == 4);
    CHECK(pool.slot_count() == 4);
    CHECK(pool.position(0).x == 4.0F);
    CHECK(pool.position(1).x == 5.0F);
    CHECK(pool.position(2).x == 2.0F);

    pool.clear();
    CHECK(pool.stats().alive == 0);
    CHECK(pool.slot_count() == 0);
}

TEST_CASE("the world steps its particles with the gravity of its physics", "[world][particle]") {
    world w;
    auto& particles   = w.system<particle_system>();
    const auto debris = particles.pool().add_recipe({.seconds = 10.0F});
    particles.pool().spawn(debris, {.position = {0.0F, 100.0F, 0.0F}});
    w.update(tick);
    CHECK(particles.pool().velocity(0).y == Catch::Approx(w.system<physics_system>().get_gravity() * tick));
}
