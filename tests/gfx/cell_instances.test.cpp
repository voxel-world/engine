#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.gfx;

using namespace vw;

namespace {

auto install(
    ecs::world& world, task_executor& executor
) -> ecs::world_grid& {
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
    return grid;
}

}  // namespace

TEST_CASE(
    "cell instances cover cold meshes and grains leaving across a vertical seam", "[gfx][cells]"
) {
    task_executor executor{2};
    ecs::world world;
    auto& grid = install(world, executor);
    auto edit  = grid.begin_edit();
    REQUIRE(edit);
    constexpr voxel grain{color_ids::amber[9], material_ids::debug_fall};
    REQUIRE(edit->set_voxel({1, 64, 2}, grain));
    REQUIRE(edit->set_voxel({7, 64, 2}, {color_ids::gray[5], material_ids::stone}));
    REQUIRE(edit->set_voxel({7, 65, 2}, grain));
    REQUIRE(edit->set_voxel({1, 62, 2}, {color_ids::gray[5], material_ids::stone}));
    REQUIRE(edit->set_voxel({1, 65, 2}, {color_ids::gray[5], material_ids::stone}));
    REQUIRE(edit->set_voxel({7, 8, 2}, grain));
    REQUIRE(edit->set_voxel({7, 7, 2}, {color_ids::gray[5], material_ids::stone}));
    REQUIRE(edit->commit());
    const auto* top    = grid.find_chunk({0, 1, 0});
    const auto* bottom = grid.find_chunk({});
    REQUIRE(top);
    REQUIRE(bottom);
    const auto source      = top->get_entity();
    const auto destination = bottom->get_entity();
    CHECK_FALSE(gfx::pending_cell_mesh::departing(world, source));
    const auto period = world.catalog().materials.get(grain.material).physics.period_ticks;
    for (uint32 step = 0; step < period; ++step) {
        world.step();
    }
    REQUIRE(grid.moving_cells().size() == 1);
    REQUIRE_FALSE(top->get_volume()->stationary_snapshot());
    REQUIRE(gfx::pending_cell_mesh::departing(world, source));
    const auto upper = gfx::pending_cell_mesh::before_upload(world, source, {});
    REQUIRE(upper);
    CHECK(upper->simulated->test(7, 1, 2));
    const auto first = gfx::pending_cell_mesh::before_upload(world, destination, {});
    REQUIRE(first);
    REQUIRE(first->simulated->test(7, 8, 2));
    CHECK_FALSE(first->simulated->test(1, 63, 2));
    gfx::cell_instances instances;
    instances.track_edits(world);
    instances.update(world, std::array{destination}, std::array{*first});
    REQUIRE(instances.shown().size() == 2);
    CHECK(instances.shown()[0].place == vec4f{15, 17, 5, 2});
    CHECK(instances.shown()[1].place == vec4f{3, 129, 5, 2});
    REQUIRE(instances.centers().size() == 1);
    for (uint32 step = 0; step < period; ++step) {
        world.step();
    }
    REQUIRE(grid.moving_cells().empty());
    const auto retained =
        gfx::pending_cell_mesh::before_upload(world, destination, std::array{*first});
    REQUIRE(retained);
    CHECK(retained->simulated == first->simulated);
    instances.update(world, std::array{destination}, std::array{*retained});
    REQUIRE(instances.shown().size() == 2);
    CHECK(instances.shown()[0].place == vec4f{15, 17, 5, 2});
    CHECK(instances.shown()[1].place == vec4f{3, 127, 5, 2});
    instances.update(world, {});
    CHECK(instances.shown().empty());
}

TEST_CASE(
    "cell instances keep motion history when flights exchange dense slots", "[gfx][cells]"
) {
    task_executor executor{2};
    ecs::world world;
    auto& grid = install(world, executor);
    gfx::cell_instances instances;
    constexpr voxel grain{color_ids::amber[9], material_ids::debug_fall};
    instances.track_edits(world);
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({0, 15, 2}, {7, 15, 2}, grain) == 8);
    REQUIRE(edit->commit());
    std::array<vec4f, 8> history{};
    for (int32 step = 1; step <= 9; ++step) {
        world.step();
        if (step == 5) {
            const auto gone = grid.moving_cells()[1].move.to;
            grid.clear_cell(gone);
        }
        instances.track_edits(world);
        instances.update(world, {});
        if (step < 3) {
            continue;
        }
        const auto cells = grid.moving_cells();
        REQUIRE(cells.size() == (step < 5 ? 8 : 7));
        REQUIRE(instances.shown().size() == cells.size());
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto& item = instances.shown()[i];
            const auto x     = static_cast<std::size_t>(cells[i].move.to.x);
            REQUIRE(x < history.size());
            CHECK(item.place.x == static_cast<float32>(2 * x + 1));
            if (step > 3) {
                CHECK(item.previous.x == history[x].x);
                CHECK(item.previous.y == history[x].y);
            }
            history[x] = item.place;
        }
    }
}

TEST_CASE(
    "a slow fall interpolates instances and ray centers up to the scheduled tick",
    "[gfx][cells][budget]"
) {
    task_executor executor{2};
    ecs::world world;
    auto& grid             = install(world, executor);
    auto& limits           = world.system<ecs::cell_simulation_system>().settings();
    limits.moves_per_tick  = 2;
    limits.starts_per_tick = 1;
    gfx::cell_instances instances;
    instances.track_edits(world);
    constexpr voxel grain{color_ids::amber[9], material_ids::debug_fall};
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({0, 15, 2}, {7, 15, 2}, grain) == 8);
    REQUIRE(edit->commit());
    std::array<float32, 8> previous{};
    bool extended = false;
    for (int32 step = 0; step < 32; ++step) {
        world.step();
        instances.track_edits(world);
        instances.update(world, {});
        const auto cells = grid.moving_cells();
        REQUIRE(instances.shown().size() == cells.size());
        REQUIRE(instances.centers().size() == cells.size());
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto& cell    = cells[i];
            const auto& shown   = instances.shown()[i];
            const auto duration = cell.next_tick - cell.tick;
            const auto age      = world.tick_count() - cell.tick;
            REQUIRE(age < duration);
            extended |= duration > 3 && age >= 3;
            const float32 start = static_cast<float32>(cell.move.from.y * 2 + 1);
            const float32 expected =
                start - 2.0F * static_cast<float32>(age) / static_cast<float32>(duration);
            CHECK(shown.place.y == Catch::Approx(expected));
            CHECK(instances.centers()[i] == vec3f{shown.place.x, shown.place.y, shown.place.z});
            auto& last = previous[static_cast<std::size_t>(cell.move.to.x)];
            if (last > 0) {
                CHECK(shown.previous.y == Catch::Approx(last));
                CHECK(shown.place.y < last);
            }
            last = shown.place.y;
        }
    }
    REQUIRE(extended);
    CHECK(grid.moving_cells().size() == 8);
}

TEST_CASE(
    "cell instances interpolate between ticks and hand off through pending terrain meshes",
    "[gfx][cells]"
) {
    task_executor executor{2};
    ecs::world world;
    auto& grid = install(world, executor);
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
    const auto mask = original->simulated;
    std::array meshes{gfx::pending_cell_mesh{pending.front(), mask, false}};
    CHECK(gfx::palette_material_of(world.catalog(), material_ids::debug_fall).y == 1.0F);
    CHECK(gfx::palette_material_of(world.catalog(), material_ids::stone).y == 0.0F);
    CHECK(original->simulated->test(1, 3, 2));
    CHECK_FALSE(original->simulated->test(1, 0, 2));
    instances.update(world, {});
    instances.track_edits(world);
    instances.update(world, pending);
    gfx::cell_instances first_frame;
    first_frame.track_edits(world);
    first_frame.update(world, pending);
    REQUIRE(first_frame.shown().size() == 1);
    CHECK(first_frame.shown()[0].previous.w == 0.0F);
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].place == vec4f{3, 7, 5, 2});
    CHECK(instances.shown()[0].look.w == 37.0F);
    instances.update(world, pending);
    CHECK(instances.shown().size() == 1);
    instances.update(world, {});
    CHECK(instances.shown().empty());
    meshes[0].separate = true;
    instances.update(world, pending, meshes);
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].place == vec4f{3, 7, 5, 2});
    CHECK(instances.shown()[0].look.w == 37.0F);
    CHECK(instances.centers().empty());
    meshes[0].separate = false;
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
    CHECK(gfx::pending_cell_mesh::departing(world, pending.front()));
    CHECK_FALSE(gfx::pending_cell_mesh::before_upload(world, pending.front(), {}));
    instances.update(world, pending, meshes);
    CHECK(instances.shown().empty());
    REQUIRE(instances.centers().size() == 1);
    CHECK(instances.centers()[0] == vec3f{3, 7, 5});
    meshes[0].separate = true;
    instances.update(world, pending, meshes);
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].place == vec4f{3, 7, 5, 2});
    CHECK(instances.shown()[0].look.x == static_cast<float32>(color_ids::amber[9].value));
    CHECK(instances.shown()[0].look.z == static_cast<float32>(material_ids::debug_fall.value));
    CHECK(instances.shown()[0].look.w == 37.0F);
    grid.set_tops({}, std::make_shared<content::top_map>(2));
    instances.update(world, {});
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].previous.w == 0.0F);
    grid.set_tops({}, std::make_shared<content::top_map>(1));
    instances.update(world, {});
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].previous.w == 1.0F);
    CHECK(instances.shown()[0].look.w == 37.0F);
    grid.drop_tops({});
    instances.update(world, {});
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].previous.w == 0.0F);
    grid.set_tops({}, std::make_shared<content::top_map>(0));
    world.update(physics::step_clock::step_seconds * 0.5F);
    instances.update(world, pending, meshes);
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
    CHECK(instances.shown()[0].previous.w == 1.0F);
    for (int32 i = 0; i < 3; ++i) {
        world.step();
    }
    REQUIRE(grid.moving_cells().empty());
    CHECK_FALSE(gfx::pending_cell_mesh::departing(world, pending.front()));
    instances.update(world, pending);
    REQUIRE(instances.shown().size() == 1);
    CHECK(instances.shown()[0].place == vec4f{3, 3, 5, 2});
    CHECK(instances.centers().empty());
    CHECK(instances.shown()[0].previous.w == 0.0F);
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
