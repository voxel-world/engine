#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

using namespace vw;
using namespace vw::ecs;
using namespace vw::gfx;

namespace {

constexpr int32 side      = 64;
constexpr float32 gravity = -300.0F;
constexpr float32 tick    = 1.0F / 60.0F;

auto ground_chunk(
    world& w
) -> std::shared_ptr<vw::content::chunk_volume> {
    auto model = vw::content::model_draft::create({side, side, side}).value();
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            model.set_voxel({x, 0, z}, color_ids::brown[4]).value();
        }
    }
    return std::make_shared<vw::content::chunk_volume>(
        w.system<model_system>().publish_static(std::move(model)).value()
    );
}

struct field {
    world w;
    world_grid grid{w};
    grid_voxels voxels{grid};
    particle_pool pool{64};
    float32 floor_top;

    field() : floor_top(static_cast<float32>(grid.world_units_per_voxel())) {
        static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
        grid.register_column({0, 0}, {0});
    }

    auto run(
        float32 seconds
    ) -> void {
        for (float32 passed = 0.0F; passed < seconds; passed += tick) {
            pool.step(tick, gravity, &voxels, nullptr);
        }
    }
};

}  // namespace

TEST_CASE(
    "a particle falls, lands on the ground and goes to sleep there", "[world][particle]"
) {
    field stand;
    const auto debris = stand.pool.add_recipe({.seconds = 10.0F, .size = 4.0F});
    stand.pool.spawn(
        debris, {.position = {100.0F, 80.0F, 100.0F}, .velocity = {30.0F, 0.0F, 0.0F}}
    );

    stand.pool.step(tick, gravity, &stand.voxels, nullptr);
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

TEST_CASE(
    "a particle that does not collide falls through the ground", "[world][particle]"
) {
    field stand;
    const auto dust = stand.pool.add_recipe({.seconds = 10.0F, .collides = false});
    stand.pool.spawn(dust, {.position = {100.0F, 40.0F, 100.0F}});
    stand.run(1.0F);
    CHECK(stand.pool.position(0).y < 0.0F);
    CHECK_FALSE(stand.pool.is_asleep(0));
}

TEST_CASE(
    "a wall turns a particle back and the ground still catches it", "[world][particle]"
) {
    field stand;
    const int32 units = stand.grid.world_units_per_voxel();
    REQUIRE(stand.grid.fill_voxels({10, 1, 0}, {10, 8, 63}, color_ids::gray[8]) > 0);
    const float32 wall = static_cast<float32>(10 * units);

    const auto debris = stand.pool.add_recipe({.seconds = 10.0F});
    stand.pool.spawn(
        debris, {.position = {wall - 20.0F, 60.0F, 200.0F}, .velocity = {200.0F, 0.0F, 0.0F}}
    );
    stand.run(3.0F);
    CHECK(stand.pool.position(0).x <= wall - 0.5F);
    CHECK(stand.pool.is_asleep(0));
}

TEST_CASE(
    "drag slows a particle and gravity can be scaled away", "[world][particle]"
) {
    particle_pool pool{8};
    const auto mote =
        pool.add_recipe({.seconds = 10.0F, .gravity_scale = 0.0F, .drag_per_second = 4.0F});
    pool.spawn(mote, {.velocity = {100.0F, 0.0F, 0.0F}});
    for (int32 step = 0; step < 60; ++step) {
        pool.step(tick, gravity, nullptr, nullptr);
    }
    CHECK(pool.velocity(0).y == 0.0F);
    CHECK(pool.velocity(0).x < 5.0F);
    CHECK(pool.velocity(0).x > 0.0F);
    CHECK(pool.position(0).x < 30.0F);
}

TEST_CASE(
    "a particle lives its seconds and shrinks over the last of them", "[world][particle]"
) {
    particle_pool pool{8};
    const auto spark = pool.add_recipe(
        {.seconds = 1.0F, .fade_seconds = 0.5F, .size = 2.0F, .gravity_scale = 0.0F, .glow = 1.0F}
    );
    pool.spawn(spark, {});
    CHECK(pool.shown_size(0) == 2.0F);
    CHECK(pool.glow(0) == 1.0F);

    pool.step(0.75F, gravity, nullptr, nullptr);
    CHECK(pool.shown_size(0) == Catch::Approx(1.0F));
    CHECK(pool.stats().alive == 1);

    pool.step(0.3F, gravity, nullptr, nullptr);
    CHECK_FALSE(pool.is_alive(0));
    CHECK(pool.stats().alive == 0);
}

TEST_CASE(
    "a particle can grow over its life before it fades", "[world][particle]"
) {
    particle_pool pool{8};
    const auto puff = pool.add_recipe(
        {.seconds       = 2.0F,
         .fade_seconds  = 0.5F,
         .size          = 1.0F,
         .gravity_scale = 0.0F,
         .size_at_end   = 5.0F}
    );
    pool.spawn(puff, {});
    CHECK(pool.shown_size(0) == 1.0F);
    pool.step(1.0F, gravity, nullptr, nullptr);
    CHECK(pool.shown_size(0) == Catch::Approx(3.0F));
    pool.step(0.75F, gravity, nullptr, nullptr);
    CHECK(pool.shown_size(0) == Catch::Approx(4.5F * 0.5F));
}

TEST_CASE(
    "a spinning particle circles its anchor, widens and keeps rising", "[world][particle]"
) {
    particle_pool pool{8};
    const auto whirl = pool.add_recipe({
        .seconds                 = 10.0F,
        .gravity_scale           = 0.0F,
        .collides                = false,
        .spin_degrees_per_second = 90.0F,
        .widen_per_second        = 2.0F,
    });
    const vec3f anchor{50.0F, 0.0F, -20.0F};
    pool.spawn(
        whirl,
        {.position = anchor + vec3f{10.0F, 0.0F, 0.0F},
         .velocity = {0.0F, 30.0F, 0.0F},
         .anchor   = anchor}
    );
    for (int32 step = 0; step < 60; ++step) {
        pool.step(tick, gravity, nullptr, nullptr);
    }
    const vec3f out = pool.position(0) - anchor;
    CHECK(out.y == Catch::Approx(30.0F).margin(0.01F));
    CHECK(std::sqrt((out.x * out.x) + (out.z * out.z)) == Catch::Approx(12.0F).margin(0.01F));
    CHECK(out.x == Catch::Approx(0.0F).margin(0.05F));
    CHECK(std::abs(out.z) == Catch::Approx(12.0F).margin(0.05F));
}

TEST_CASE(
    "a full pool gives the oldest slot to the newest particle", "[world][particle]"
) {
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

TEST_CASE(
    "the world steps its particles with the gravity of its physics", "[world][particle]"
) {
    world w;
    install_presentation(w);
    auto& particles   = w.system<particle_system>();
    const auto debris = particles.pool().add_recipe({.seconds = 10.0F});
    particles.pool().spawn(debris, {.position = {0.0F, 100.0F, 0.0F}});
    w.update(tick);
    CHECK(
        particles.pool().velocity(0).y ==
        Catch::Approx(w.system<physics_system>().get_gravity() * tick)
    );
}

namespace {

class floor_below_zero final : public physics::voxel_field {
public:
    [[nodiscard]] auto cell_units() const -> float32 override {
        return 4.0F;
    }

    [[nodiscard]] auto read(
        const physics::cell_box& region, std::span<uint8> solid
    ) const -> bool override {
        ++reads;
        for (int32 y = region.low.y; y <= region.high.y; ++y) {
            for (int32 z = region.low.z; z <= region.high.z; ++z) {
                for (int32 x = region.low.x; x <= region.high.x; ++x) {
                    solid[region.index_of({x, y, z})] = y < 0 ? 1 : 0;
                }
            }
        }
        return true;
    }

    mutable uint32 reads = 0;
};

class fixture_cells final : public physics::voxel_field {
public:
    [[nodiscard]] auto cell_units() const -> float32 override {
        return 4.0F;
    }

    [[nodiscard]] auto read(
        const physics::cell_box& region, std::span<uint8> solid
    ) const -> bool override {
        std::ranges::fill(solid.first(region.cell_count()), uint8{0});
        return true;
    }

    [[nodiscard]] auto holds_fixture(
        const vec3i& cell
    ) const -> bool override {
        return marked.contains(cell);
    }

    physics::cell_box marked{.low = {0, 0, 0}, .high = {4, 4, 4}};
};

struct crate_yard {
    fixture_cells field;
    physics::space bodies;
    physics::body_id crate = bodies.add({
        .box    = physics::upright_box({0.0F, 0.0F, 0.0F}, {20.0F, 20.0F, 20.0F}),
        .layer  = spatial_layer::fixture,
        .motion = physics::body_motion::fixed,
    });
    particle_pool pool{8};

    auto run(
        float32 seconds
    ) -> void {
        for (float32 passed = 0.0F; passed < seconds; passed += tick) {
            pool.step(tick, gravity, &field, &bodies);
        }
    }
};

}  // namespace

TEST_CASE(
    "the pool steps over any voxel field, not only the world grid", "[world][particle]"
) {
    const floor_below_zero ground;
    particle_pool pool{8};
    const auto debris = pool.add_recipe({.seconds = 10.0F, .size = 2.0F});
    pool.spawn(debris, {.position = {10.0F, 30.0F, 10.0F}});
    for (int32 step = 0; step < 180; ++step) {
        pool.step(tick, gravity, &ground, nullptr);
    }
    CHECK(pool.is_asleep(0));
    CHECK(pool.position(0).y >= 1.0F);
    CHECK(pool.position(0).y < 2.0F);
}

TEST_CASE(
    "a particle bounces off a fixture and comes to lie on it", "[world][particle]"
) {
    crate_yard yard;
    const auto spark = yard.pool.add_recipe({.seconds = 10.0F, .size = 2.0F, .bounce = 0.5F});
    yard.pool.spawn(spark, {.position = {10.0F, 40.0F, 10.0F}});

    bool bounced = false;
    for (int32 step = 0; step < 120 && !bounced; ++step) {
        yard.pool.step(tick, gravity, &yard.field, &yard.bodies);
        bounced = yard.pool.velocity(0).y > 0.0F;
    }
    CHECK(bounced);
    CHECK(yard.pool.position(0).y >= 21.0F - 0.01F);

    yard.run(2.0F);
    CHECK(yard.pool.position(0).y == Catch::Approx(21.0F).margin(0.1F));
    CHECK_FALSE(yard.pool.is_asleep(0));
}

TEST_CASE(
    "a particle flies through a fixture outside the cells the field marks", "[world][particle]"
) {
    crate_yard yard;
    yard.field.marked = {};
    const auto spark  = yard.pool.add_recipe({.seconds = 10.0F, .size = 2.0F});
    yard.pool.spawn(spark, {.position = {10.0F, 40.0F, 10.0F}});
    yard.run(1.0F);
    CHECK(yard.pool.position(0).y < 0.0F);
}

TEST_CASE(
    "a particle flies through bodies other than fixtures, and through all of them when it does not "
    "collide",
    "[world][particle]"
) {
    crate_yard thing;
    thing.bodies.set_layer(thing.crate, spatial_layer::prop);
    const auto spark = thing.pool.add_recipe({.seconds = 10.0F, .size = 2.0F});
    thing.pool.spawn(spark, {.position = {10.0F, 40.0F, 10.0F}});
    thing.run(1.0F);
    CHECK(thing.pool.position(0).y < 0.0F);

    crate_yard yard;
    const auto ghost = yard.pool.add_recipe({.seconds = 10.0F, .size = 2.0F, .collides = false});
    yard.pool.spawn(ghost, {.position = {10.0F, 40.0F, 10.0F}});
    yard.run(1.0F);
    CHECK(yard.pool.position(0).y < 0.0F);
}

TEST_CASE(
    "a particle born inside a body flies out of it", "[world][particle]"
) {
    crate_yard yard;
    const auto spark =
        yard.pool.add_recipe({.seconds = 10.0F, .size = 2.0F, .gravity_scale = 0.0F});
    yard.pool.spawn(spark, {.position = {10.0F, 10.0F, 10.0F}, .velocity = {100.0F, 0.0F, 0.0F}});
    yard.run(0.5F);
    CHECK(yard.pool.position(0).x > 40.0F);
}

TEST_CASE(
    "a particle lying on a fixture falls once the fixture is gone", "[world][particle]"
) {
    crate_yard yard;
    const auto spark = yard.pool.add_recipe({.seconds = 10.0F, .size = 2.0F});
    yard.pool.spawn(spark, {.position = {10.0F, 30.0F, 10.0F}});
    yard.run(1.0F);
    REQUIRE(yard.pool.position(0).y == Catch::Approx(21.0F).margin(0.1F));

    yard.bodies.remove(yard.crate);
    yard.run(0.5F);
    CHECK(yard.pool.position(0).y < 10.0F);
}

namespace {

class probe_count final : public physics::voxel_field {
public:
    probe_count(
        const grid_voxels& inner, bool keeps_open
    )
        : inner_{&inner}, keeps_open_{keeps_open} {}

    [[nodiscard]] auto cell_units() const -> float32 override {
        return inner_->cell_units();
    }

    [[nodiscard]] auto read(
        const physics::cell_box& region, std::span<uint8> solid
    ) const -> bool override {
        return inner_->read(region, solid);
    }

    [[nodiscard]] auto solid_at(
        const vec3i& cell
    ) const -> bool override {
        return inner_->solid_at(cell);
    }

    [[nodiscard]] auto probe(
        const vec3i& cell
    ) const -> physics::cell_probe override {
        ++probes;
        physics::cell_probe found = inner_->probe(cell);
        found.open_side           = keeps_open_ ? found.open_side : 0;
        return found;
    }

    mutable uint32 probes = 0;

private:
    const grid_voxels* inner_;
    bool keeps_open_;
};

}  // namespace

TEST_CASE(
    "a particle that skips probes inside open cubes goes exactly where one probing every step goes",
    "[world][particle]"
) {
    field stand;
    const int32 units = stand.grid.world_units_per_voxel();
    for (int32 pillar = 0; pillar < 12; ++pillar) {
        for (int32 y = 1; y < 4 + pillar; ++y) {
            stand.grid.set_voxel(
                {(6 + pillar * 4) * units, y * units, (10 + pillar * 3) * units}, color_ids::gray[8]
            );
        }
    }
    const grid_voxels voxels{stand.grid};
    const probe_count skipping{voxels, true};
    const probe_count probing{voxels, false};
    particle_pool skips{64};
    particle_pool probes{64};
    const particle_recipe debris{.seconds = 10.0F, .size = 2.0F, .bounce = 0.4F, .slide = 0.7F};
    const auto in_skips  = skips.add_recipe(debris);
    const auto in_probes = probes.add_recipe(debris);
    std::mt19937 dice{23U};
    std::uniform_real_distribution<float32> unit{-1.0F, 1.0F};
    for (int32 index = 0; index < 64; ++index) {
        const particle_seed seed{
            .position =
                {500.0F + unit(dice) * 300.0F,
                 700.0F + unit(dice) * 200.0F,
                 500.0F + unit(dice) * 300.0F},
            .velocity = {unit(dice) * 80.0F, unit(dice) * 200.0F, unit(dice) * 80.0F},
        };
        skips.spawn(in_skips, seed);
        probes.spawn(in_probes, seed);
    }
    for (int32 step = 0; step < 300; ++step) {
        skips.step(tick, gravity, &skipping, nullptr);
        probes.step(tick, gravity, &probing, nullptr);
    }
    for (uint32 slot = 0; slot < 64; ++slot) {
        INFO("slot " << slot);
        CHECK(skips.position(slot) == probes.position(slot));
        CHECK(skips.velocity(slot) == probes.velocity(slot));
        CHECK(skips.is_asleep(slot) == probes.is_asleep(slot));
    }
    CHECK(skips.stats().asleep > 16);
    CHECK(skipping.probes * 2 < probing.probes);
}

TEST_CASE(
    "a voxel put into the open cube a particle remembers stops it", "[world][particle]"
) {
    world w;
    install_presentation(w);
    auto made        = std::make_unique<world_grid>(w, 8);
    world_grid& grid = *made;
    w.system<world_grid_system>().set_grid(std::move(made));
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    auto& particles = w.system<particle_system>();
    const auto falling =
        particles.pool().add_recipe({.seconds = 10.0F, .size = 2.0F, .gravity_scale = 0.0F});
    particles.pool().spawn(
        falling, {.position = {100.0F, 150.0F, 100.0F}, .velocity = {0.0F, -30.0F, 0.0F}}
    );

    for (int32 step = 0; step < 10; ++step) {
        particles.update(tick);
    }
    REQUIRE(particles.pool().position(0).y < 150.0F);
    REQUIRE(particles.pool().position(0).y > 136.0F);
    grid.set_voxel({96, 128, 96}, color_ids::gray[8]);

    float32 lowest = particles.pool().position(0).y;
    for (int32 step = 0; step < 120; ++step) {
        particles.update(tick);
        lowest = std::min(lowest, particles.pool().position(0).y);
    }
    CHECK(lowest >= 137.0F);
    CHECK(particles.pool().is_asleep(0));
    CHECK(particles.pool().position(0).y < 140.0F);
}

TEST_CASE(
    "a column change forgets a particle open cube above chunk zero", "[world][particle][world_read]"
) {
    world w;
    install_presentation(w);
    world_grid grid{w, 8};
    static_cast<void>(grid.place_chunk({0, 2, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {2});
    const grid_voxels voxels{grid};
    particle_pool pool{1};
    const auto falling = pool.add_recipe({.seconds = 10.0F, .size = 2.0F, .gravity_scale = 0.0F});
    pool.spawn(falling, {.position = {100.0F, 1174.0F, 100.0F}, .velocity = {0.0F, -30.0F, 0.0F}});
    for (int32 step = 0; step < 10; ++step) {
        pool.step(tick, gravity, &voxels, nullptr);
    }
    grid.set_voxel({96, 1152, 96}, color_ids::gray[8]);
    const std::array changes{occupancy_change{.chunk = {0, 0, 0}, .whole_column = true}};
    pool.forget_open_cubes(changes);
    float32 lowest = pool.position(0).y;
    for (int32 step = 0; step < 120; ++step) {
        pool.step(tick, gravity, &voxels, nullptr);
        lowest = std::min(lowest, pool.position(0).y);
    }
    CHECK(lowest >= 1161.0F);
    CHECK(pool.is_asleep(0));
}

TEST_CASE(
    "known air holds a fixture without a terrain model and particles find its precise body",
    "[fixture][placement]"
) {
    world w;
    auto grid   = std::make_unique<world_grid>(w, 8);
    auto& field = *grid;
    w.system<world_grid_system>().set_grid(std::move(grid));
    auto ground_model =
        vw::content::model_draft::create({chunk::size, chunk::size, chunk::size}).value();
    ground_model.fill(color_ids::brown[4]).value();
    static_cast<void>(field.place_chunk(
        {0, 0, 0},
        std::make_shared<vw::content::chunk_volume>(
            w.system<model_system>().publish_static(std::move(ground_model)).value()
        )
    ));
    field.register_column({0, 0}, {0});
    const entity chest =
        w.create().with<transform_component>().with<spatial_component>().get_entity();
    w.edit<transform_component>(chest).set_position({100.0F, 512.0F, 100.0F});
    w.edit<spatial_component>(chest).layer = spatial_layer::fixture;
    w.modify(chest)
        .with(
            collider_component{{
                collider_box{
                    .name     = "body",
                    .position = {0.0F, 2.0F, 0.0F},
                    .size     = {4.0F, 4.0F, 4.0F},
                    .layers   = spatial_layer::solid
                },
            }}
        )
        .with<fixture_component>();
    REQUIRE(field.seat_fixture(chest, {.low = {12, 64, 12}, .high = {12, 64, 12}}));
    CHECK(field.find_chunk({0, 1, 0}) == nullptr);
    CHECK(field.cell_at({12, 64, 12})->kind == occupant_kind::fixture);
    const grid_voxels voxels{field};
    CHECK(voxels.holds_fixture({12, 64, 12}));
    CHECK(voxels.probe({12, 64, 12}).fixture);
    CHECK_FALSE(voxels.probe({12, 64, 12}).solid);
    CHECK(voxels.probe({2, 64, 12}).open_side == 8);
    CHECK(voxels.cube_at({12, 64, 12}).kind == physics::cell_kind::open);
    std::array<uint8, 1> solid{1};
    REQUIRE(voxels.read({.low = {12, 64, 12}, .high = {12, 64, 12}}, solid));
    CHECK(solid[0] == 0);
    particle_pool particles{1};
    const auto recipe = particles.add_recipe(
        {.seconds = 10.0F, .size = 2.0F, .gravity_scale = 0.0F, .bounce = 0.0F}
    );
    particles.spawn(
        recipe, {.position = {20.0F, 514.0F, 100.0F}, .velocity = {100.0F, 0.0F, 0.0F}}
    );
    const auto& bodies = w.system<physics_system>().space();
    for (uint32 step = 0; step < 150; ++step) {
        particles.step(1.0F / 60.0F, 0.0F, &voxels, &bodies);
    }
    CHECK(particles.position(0).x > 20.0F);
    CHECK(particles.position(0).x <= 97.01F);
    const auto exact = bodies.cast_ray(
        nullptr, {100.0F, 530.0F, 100.0F}, {100.0F, 500.0F, 100.0F}, spatial_layer::fixture
    );
    REQUIRE(exact);
    CHECK_FALSE(bodies.cast_ray(
        nullptr, {96.0F, 530.0F, 100.0F}, {96.0F, 500.0F, 100.0F}, spatial_layer::fixture
    ));
    w.destroy(chest);
    CHECK(field.fixture_at({12, 64, 12}) == invalid_entity);
    CHECK(bodies.body_count() == 0);
}
