#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.gfx;

using namespace vw;

TEST_CASE(
    "cell instances interpolate between ticks and hand off only on mesh upload", "[gfx][cells]"
) {
    task_executor executor{2};
    ecs::world world;
    auto& host = world.system<ecs::world_grid_system>();
    host.set_grid(std::make_unique<ecs::world_grid>(world, 2));
    host.set_generator(
        std::make_unique<ecs::generation_queue>(
            content::world_store::in_memory({}, {}), nullptr, executor, 1
        )
    );
    const auto viewer =
        world.create()
            .with<ecs::transform_component>()
            .with<ecs::world_view_component>()
            .get_entity();
    world.edit<ecs::world_view_component>(viewer).shells = {
        .near      = {.radius = 1, .half_height = 1},
        .visible   = {.radius = 1, .half_height = 2},
        .far_tiles = 0
    };
    world.system<ecs::cell_simulation_system>().settings().stagger = false;
    world.update(0.0F);
    auto& grid = *host.grid();
    grid.register_column({0, 0}, {});
    gfx::cell_instances instances;
    instances.track_edits(world);
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({1, 0, 2}, {color_ids::gray[5], material_ids::stone}));
    REQUIRE(edit->set_voxel({1, 3, 2}, {color_ids::amber[9], material_ids::debug_fall}));
    REQUIRE(edit->set_state({1, 3, 2}, voxel_state{37}));
    REQUIRE(edit->commit());
    const auto* chunk = grid.find_chunk({});
    REQUIRE(chunk);
    const std::array pending{chunk->get_entity()};
    gfx::mesh_pool pool{world.catalog(), executor};
    const auto& volume = chunk->get_volume();
    const auto version = gfx::mesh_version::of(chunk->get_model(), volume.get());
    REQUIRE(pool.request_mesh(chunk->get_model(), volume));
    pool.wait_for_generation();
    pool.process_completed(64);
    const auto* original = pool.get(version);
    REQUIRE(original);
    REQUIRE(original->simulated);
    CHECK(original->simulated->test(1, 3, 2));
    CHECK_FALSE(original->simulated->test(1, 0, 2));
    instances.update(world, {});
    instances.track_edits(world);
    instances.update(world, pending);
    gfx::cell_instances first_frame;
    first_frame.track_edits(world);
    first_frame.update(world, pending);
    REQUIRE(first_frame.shown().size() == 1);
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].place == vec4f{3, 7, 5, 2});
    CHECK(instances.shown()[0].look.w == 37.0F);
    instances.update(world, pending);
    CHECK(instances.shown().size() == 1);
    instances.update(world, {});
    CHECK(instances.shown().empty());
    for (int32 i = 0; i < 3; ++i) {
        world.step();
    }
    const auto still = gfx::mesh_version::of(chunk->get_model(), volume.get());
    REQUIRE(still != version);
    REQUIRE(pool.request_mesh(chunk->get_model(), volume));
    pool.wait_for_generation();
    pool.process_completed(64);
    const auto* terrain = pool.get(still);
    REQUIRE(terrain);
    CHECK_FALSE(terrain->simulated);
    instances.update(world, pending);
    CHECK(instances.shown().empty());
    REQUIRE(instances.centers().size() == 1);
    CHECK(instances.centers()[0] == vec3f{3, 7, 5});
    instances.update(world, {});
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].place == vec4f{3, 7, 5, 2});
    CHECK(instances.shown()[0].look.x == static_cast<float32>(color_ids::amber[9].value));
    CHECK(instances.shown()[0].look.z == static_cast<float32>(material_ids::debug_fall.value));
    CHECK(instances.shown()[0].look.w == 37.0F);
    world.update(physics::step_clock::step_seconds * 0.5F);
    instances.update(world, pending);
    REQUIRE(instances.shown().size() == 1);
    REQUIRE(instances.centers().size() == 1);
    CHECK(instances.shown()[0].place.y == Catch::Approx(7.0F - 1.0F / 3.0F));
    CHECK(instances.shown()[0].place.y == instances.centers()[0].y);
    CHECK(instances.shown()[0].previous.y == 7.0F);
    for (int32 i = 0; i < 3; ++i) {
        world.step();
    }
    instances.update(world, {});
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].previous.y == Catch::Approx(7.0F - 1.0F / 3.0F));
    for (int32 i = 0; i < 3; ++i) {
        world.step();
    }
    REQUIRE(grid.moving_cells().empty());
    instances.update(world, pending);
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].place == vec4f{3, 3, 5, 2});
    CHECK(instances.centers().empty());
    instances.track_edits(world);
    auto clear = grid.begin_edit();
    REQUIRE(clear);
    REQUIRE(clear->set_voxel({1, 1, 2}, {}));
    REQUIRE(clear->commit());
    auto replace = grid.begin_edit();
    REQUIRE(replace);
    REQUIRE(replace->set_voxel({1, 1, 2}, {color_ids::amber[9], material_ids::debug_fall}));
    REQUIRE(replace->set_state({1, 1, 2}, voxel_state{18}));
    REQUIRE(replace->commit());
    instances.track_edits(world);
    instances.update(world, pending);
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].look.w == 18.0F);
    instances.update(world, {});
    CHECK(instances.shown().empty());
}
