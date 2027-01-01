#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.testing;
import vw.testing.scratch;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 level = 5;
constexpr vec3i seam{17, level* chunk::size, 19};
constexpr vec3i down{0, -1, 0};
constexpr voxel falling{color_ids::amber[9], material_ids::debug_fall};
constexpr voxel_state marker{43};
constexpr residency_shells view{
    .near      = {.radius = 1, .half_height = 1},
    .visible   = {.radius = 2, .half_height = 2},
    .far_tiles = 1
};

auto observe(
    world& w, entity viewer, int32 at
) -> void {
    const auto tick  = w.tick_count();
    const auto units = static_cast<float32>(chunk::size * default_world_units_per_voxel);
    w.edit<transform_component>(viewer).set_position(
        vec3f{0.5F, static_cast<float32>(at) + 0.5F, 0.5F} * units
    );
    auto& host       = w.system<world_grid_system>();
    const auto ready = testing::wait_for_background_work([&] {
        w.update(0.0F);
        return host.status().near_ready && host.streaming_settled() && host.light_settled();
    });
    INFO(
        "near " << host.status().near_ready << " streaming " << host.streaming_settled()
                << " light " << host.light_settled() << " reads " << host.get_stats().reads_pending
                << " tiles " << host.status().tiles_pending
    );
    REQUIRE(ready);
    REQUIRE(w.tick_count() == tick);
}

auto install(
    world& w, task_executor& jobs, const std::shared_ptr<content::world_store>& store
) -> entity {
    auto& host = w.system<world_grid_system>();
    host.set_grid(std::make_unique<world_grid>(w));
    host.set_generator(std::make_unique<generation_queue>(store, generation_levels{}, jobs));
    host.set_saver(std::make_unique<checkpoint_writer>(store, jobs));
    const auto viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).shells = view;
    observe(w, viewer, level);
    return viewer;
}

auto advance_material(
    world& w
) -> void {
    const auto period = w.catalog().materials.get(falling.material).physics.period_ticks;
    REQUIRE(period > 0);
    for (uint32 step = 0; step < period; ++step) {
        w.step();
    }
}

auto check_grain(
    const world_grid& grid, vec3i at, bool active
) -> void {
    const auto* held = grid.find_chunk({0, at.y >> 6, 0});
    REQUIRE(held != nullptr);
    REQUIRE(grid.matter_at(at) == falling);
    REQUIRE(grid.get_state(at * grid.world_units_per_voxel()) == marker);
    CHECK(grid.matter_at(at - down).is_empty());
    cell_activity expected;
    if (active) {
        expected.set(
            static_cast<std::size_t>((at.x >> 3) + ((at.z >> 3) << 3) + (((at.y & 63) >> 3) << 6))
        );
    }
    REQUIRE(held->activity() == expected);
}

}  // namespace

TEST_CASE(
    "a falling cell waits for both sides of the chunk seam to be in the near shell",
    "[world][cells][residency][persistence]"
) {
    const auto store = testing::prepared_world(testing::prepared_terrain::shallow);
    REQUIRE(store);
    task_executor jobs;
    world w;
    const auto viewer = install(w, jobs, *store);
    auto& host        = w.system<world_grid_system>();
    auto& grid        = *host.grid();
    auto edit         = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel(seam, falling));
    REQUIRE(edit->set_state(seam, marker));
    REQUIRE(edit->commit());

    observe(w, viewer, level + 1);
    REQUIRE(host.planner().is_near({0, level, 0}));
    REQUIRE_FALSE(host.planner().is_near({0, level - 1, 0}));
    REQUIRE(grid.chunk_kind({0, level - 1, 0}) == world_chunk_kind::air);
    advance_material(w);
    check_grain(grid, seam, true);
    CHECK_FALSE(grid.has_chunk({0, level - 1, 0}));
    CHECK(w.system<cell_simulation_system>().stats().moves == 0);

    observe(w, viewer, level);
    check_grain(grid, seam, true);
    advance_material(w);
    check_grain(grid, seam + down, true);
    CHECK(w.system<cell_simulation_system>().stats().moves == 1);
}

TEST_CASE(
    "a guest loading a sleeping cell at a chunk seam preserves the server mask",
    "[world][cells][storage][persistence]"
) {
    const testing::scratch_directory scratch{"cell-guest"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    {
        const auto store = testing::open_prepared_world(testing::prepared_terrain::shallow, root);
        REQUIRE(store);
        world server;
        static_cast<void>(install(server, jobs, *store));
        auto& grid = *server.system<world_grid_system>().grid();
        auto edit  = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(seam, falling));
        REQUIRE(edit->set_state(seam, marker));
        REQUIRE(edit->set_voxel(seam + down, color_ids::gray[8]));
        REQUIRE(edit->commit());
        advance_material(server);
        check_grain(grid, seam, false);
    }
    const auto store =
        content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
    REQUIRE(store);
    world guest;
    auto& simulation              = guest.system<cell_simulation_system>();
    simulation.settings().enabled = false;
    static_cast<void>(install(guest, jobs, *store));
    const auto& grid = *guest.system<world_grid_system>().grid();
    check_grain(grid, seam, false);
    advance_material(guest);
    check_grain(grid, seam, false);
    CHECK(simulation.stats().jobs == 0);
}

TEST_CASE(
    "a falling cell survives streaming and a cold restart then sleeps and wakes on support removal",
    "[world][cells][storage][persistence]"
) {
    const testing::scratch_directory scratch{"cell-simulation"};
    const auto root         = scratch.path() / "world";
    constexpr vec3i start   = seam + vec3i{0, 26, 0};
    constexpr vec3i support = start + down * 4;
    task_executor jobs;
    {
        const auto store = testing::open_prepared_world(testing::prepared_terrain::shallow, root);
        REQUIRE(store);
        world w;
        const auto viewer = install(w, jobs, *store);
        auto& host        = w.system<world_grid_system>();
        auto& grid        = *host.grid();
        auto edit         = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(start, falling));
        REQUIRE(edit->set_state(start, marker));
        REQUIRE(edit->set_voxel(support, color_ids::gray[8]));
        REQUIRE(edit->commit());
        advance_material(w);
        check_grain(grid, start + down, true);

        w.modify(viewer).without<world_view_component>();
        REQUIRE(testing::wait_for_background_work([&] {
            w.update(0.0F);
            return !grid.has_column({0, 0});
        }));
        REQUIRE_FALSE(grid.has_chunk({0, level, 0}));
        w.modify(viewer).with<world_view_component>(world_view_component{.shells = view});
        observe(w, viewer, level);
        REQUIRE(host.saver()->stats().failures == 0);
        check_grain(grid, start + down, true);
        advance_material(w);
        check_grain(grid, start + down * 2, true);
    }
    {
        const auto store =
            content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
        REQUIRE(store);
        world w;
        static_cast<void>(install(w, jobs, *store));
        auto& grid = *w.system<world_grid_system>().grid();
        check_grain(grid, start + down * 2, true);
        advance_material(w);
        check_grain(grid, support - down, true);
        advance_material(w);
        check_grain(grid, support - down, false);
        CHECK(w.system<cell_simulation_system>().stats().moves == 1);
    }
    {
        const auto store =
            content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
        REQUIRE(store);
        world w;
        static_cast<void>(install(w, jobs, *store));
        auto& grid = *w.system<world_grid_system>().grid();
        check_grain(grid, support - down, false);
        advance_material(w);
        CHECK(w.system<cell_simulation_system>().stats().jobs == 0);
        auto edit = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(support, {}));
        REQUIRE(edit->commit());
        check_grain(grid, support - down, true);
        advance_material(w);
        check_grain(grid, support, true);
        CHECK(w.system<cell_simulation_system>().stats().moves == 1);
    }
}
