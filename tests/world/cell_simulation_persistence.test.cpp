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
    w.system<cell_simulation_system>().settings().stagger = false;
    auto& host                                            = w.system<world_grid_system>();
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
    const auto page =
        static_cast<std::size_t>((at.x >> 3) + ((at.z >> 3) << 3) + (((at.y & 63) >> 3) << 6));
    if (active) {
        expected.set(page);
        const auto* cells = held->active_cells(page);
        REQUIRE(cells);
        cell_activity exact;
        exact.set(static_cast<std::size_t>((at.x & 7) + ((at.z & 7) << 3) + ((at.y & 7) << 6)));
        CHECK(*cells == exact);
    } else {
        CHECK(held->active_cells(page) == nullptr);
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
    "only the falling cell resumes beside a sleeping bridge on the bottom page",
    "[world][cells][storage][persistence][activity]"
) {
    const testing::scratch_directory scratch{"cell-bridge"};
    const auto root      = scratch.path() / "world";
    constexpr vec3i end  = seam + vec3i{2, 0, 0};
    constexpr vec3i edge = seam + vec3i{5, 0, 0};
    const auto sleeping  = [&](const world_grid& grid) {
        for (auto cell = seam; cell.x <= end.x; ++cell.x) {
            CHECK(grid.matter_at(cell) == falling);
            CHECK(grid.matter_at(cell + down).is_empty());
        }
    };
    task_executor jobs;
    {
        const auto store = testing::open_prepared_world(testing::prepared_terrain::shallow, root);
        REQUIRE(store);
        world server;
        const auto viewer             = install(server, jobs, *store);
        auto& grid                    = *server.system<world_grid_system>().grid();
        auto& simulation              = server.system<cell_simulation_system>();
        simulation.settings().enabled = false;
        auto bridge                   = grid.begin_edit();
        REQUIRE(bridge);
        REQUIRE(bridge->fill_voxels(seam, end, falling));
        REQUIRE(bridge->commit());
        simulation.settings().enabled = true;
        auto drop                     = grid.begin_edit();
        REQUIRE(drop);
        REQUIRE(drop->set_voxel(edge - down, falling));
        REQUIRE(drop->set_state(edge - down, marker));
        REQUIRE(drop->commit());
        check_grain(grid, edge - down, true);
        const auto cursor = grid.edit_serial();
        advance_material(server);
        check_grain(grid, edge, true);
        const auto edits = grid.edits_since(cursor);
        REQUIRE(edits);
        REQUIRE(edits->size() == 1);
        const auto& batch = edits->front();
        REQUIRE(batch.chunks.size() == 1);
        REQUIRE(batch.chunks.front().active_cells.size() == 1);
        CHECK(batch.chunks.front().active_cells.front().cells.count() == 1);
        observe(server, viewer, level + 1);
        advance_material(server);
        check_grain(grid, edge, true);
        sleeping(grid);
        server.modify(viewer).without<world_view_component>();
        REQUIRE(testing::wait_for_background_work([&] {
            server.update(0.0F);
            return !grid.has_column({0, 0});
        }));
        server.modify(viewer).with<world_view_component>(world_view_component{.shells = view});
        observe(server, viewer, level + 1);
        advance_material(server);
        check_grain(grid, edge, true);
        sleeping(grid);
    }
    {
        const auto store =
            content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
        REQUIRE(store);
        world guest;
        auto& simulation              = guest.system<cell_simulation_system>();
        simulation.settings().enabled = false;
        static_cast<void>(install(guest, jobs, *store));
        const auto& grid = *guest.system<world_grid_system>().grid();
        advance_material(guest);
        check_grain(grid, edge, true);
        sleeping(grid);
        CHECK(simulation.stats().jobs == 0);
    }
    {
        const auto store =
            content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
        REQUIRE(store);
        world server;
        static_cast<void>(install(server, jobs, *store));
        auto& grid = *server.system<world_grid_system>().grid();
        check_grain(grid, edge, true);
        advance_material(server);
        check_grain(grid, edge + down, true);
        sleeping(grid);
        CHECK(server.system<cell_simulation_system>().stats().moves == 1);
    }
    {
        const auto store =
            content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
        REQUIRE(store);
        world server;
        static_cast<void>(install(server, jobs, *store));
        auto& grid      = *server.system<world_grid_system>().grid();
        const auto* top = grid.find_chunk({0, level, 0});
        REQUIRE(top);
        CHECK(top->activity().none());
        advance_material(server);
        sleeping(grid);
        grid.wake_cells(seam, end);
        advance_material(server);
        for (auto cell = seam; cell.x <= end.x; ++cell.x) {
            CHECK(grid.matter_at(cell).is_empty());
            CHECK(grid.matter_at(cell + down) == falling);
        }
    }
}

TEST_CASE(
    "legacy ACTV restores simulated cells on flagged pages only",
    "[world][cells][storage][persistence][activity]"
) {
    const testing::scratch_directory scratch{"cell-legacy"};
    const auto root      = scratch.path() / "world";
    constexpr vec3i next = seam + vec3i{8, 0, 0};
    task_executor jobs;
    {
        const auto store = testing::open_prepared_world(testing::prepared_terrain::shallow, root);
        REQUIRE(store);
        world server;
        server.system<cell_simulation_system>().settings().enabled = false;
        static_cast<void>(install(server, jobs, *store));
        auto& grid = *server.system<world_grid_system>().grid();
        auto edit  = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(seam, falling));
        REQUIRE(edit->set_state(seam, marker));
        REQUIRE(edit->set_voxel(next, falling));
        REQUIRE(edit->commit());
        auto* held = grid.get_chunk({0, level, 0});
        REQUIRE(held);
        cell_activity pages;
        pages.set(2 + 8 * 2);
        held->set_activity(pages);
        CHECK(held->active_cells(2 + 8 * 2) == nullptr);
    }
    const auto store =
        content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
    REQUIRE(store);
    world server;
    static_cast<void>(install(server, jobs, *store));
    const auto& grid = *server.system<world_grid_system>().grid();
    check_grain(grid, seam, true);
    advance_material(server);
    check_grain(grid, seam + down, true);
    CHECK(grid.matter_at(next) == falling);
    CHECK(grid.matter_at(next + down).is_empty());
}

TEST_CASE(
    "replacing a moving grain with solid terrain raises the sky surface", "[world][cells][sky]"
) {
    const auto store = testing::prepared_world(testing::prepared_terrain::shallow);
    REQUIRE(store);
    task_executor jobs;
    world w;
    const auto viewer = install(w, jobs, *store);
    auto& grid        = *w.system<world_grid_system>().grid();
    const auto at     = seam - down;
    auto edit         = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel(at, falling));
    REQUIRE(edit->commit());
    advance_material(w);
    observe(w, viewer, level);
    REQUIRE(grid.moving_cells().size() == 1);
    REQUIRE(grid.tops_of({0, 0}));
    REQUIRE(grid.tops_of({0, 0})->at(seam.x, seam.z) < seam.y);
    auto replace = grid.begin_edit();
    REQUIRE(replace);
    REQUIRE(replace->set_voxel(seam, {color_ids::gray[8], material_ids::stone}));
    REQUIRE(replace->commit());
    observe(w, viewer, level);
    CHECK(grid.moving_cells().empty());
    CHECK(grid.tops_of({0, 0})->at(seam.x, seam.z) == seam.y);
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
        observe(w, viewer, level);
        REQUIRE(grid.tops_of({0, 0}));
        CHECK(grid.tops_of({0, 0})->at(start.x, start.z) == support.y);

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
        REQUIRE(grid.tops_of({0, 0}));
        CHECK(grid.tops_of({0, 0})->at(start.x, start.z) == start.y - 2);
        advance_material(w);
        check_grain(grid, support - down, true);
        advance_material(w);
        check_grain(grid, support - down, false);
        w.update(0.0F);
        REQUIRE(grid.tops_of({0, 0}));
        CHECK(grid.tops_of({0, 0})->at(start.x, start.z) == support.y + 1);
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
