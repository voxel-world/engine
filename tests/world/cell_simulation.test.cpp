#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;
import vw.world.content;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr voxel grain{color_ids::amber[9], material_ids::debug_fall};
constexpr voxel support{color_ids::gray[5], material_ids::stone};

class cell_world {
public:
    explicit cell_world(
        int32 workers = 2, const voxel_catalog& catalog = default_voxel_catalog()
    )
        : executor{workers}, w{catalog} {
        auto& host = w.system<world_grid_system>();
        host.set_grid(std::make_unique<world_grid>(w, 1));
        host.set_generator(
            std::make_unique<generation_queue>(
                content::world_store::in_memory({}, {}), nullptr, executor, 1
            )
        );
        viewer = w.create().with<transform_component>().with<world_view_component>().get_entity();
        w.edit<world_view_component>(viewer).shells = {
            .near      = {.radius = 1, .half_height = 1},
            .visible   = {.radius = 1, .half_height = 2},
            .far_tiles = 0
        };
        w.update(0.0F);
        grid().register_column({0, 0}, {});
        grid().register_column({-1, 0}, {});
    }

    auto grid() -> world_grid& {
        return *w.system<world_grid_system>().grid();
    }
    auto sim() -> cell_simulation_system& {
        return w.system<cell_simulation_system>();
    }
    auto place(
        vec3i at, voxel value, voxel_state state = {}
    ) -> void {
        auto edit = grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(at, value));
        if (state.bits) {
            REQUIRE(edit->set_state(at, state));
        }
        REQUIRE(edit->commit());
    }
    auto advance(
        int32 ticks
    ) -> void {
        for (int32 i = 0; i < ticks; ++i) {
            w.step();
        }
    }
    task_executor executor;
    world w;
    entity viewer;
};

auto require_equal(
    cell_world& a, cell_world& b
) -> void {
    for (int32 x = -12; x <= 12; ++x) {
        for (int32 y = 0; y <= 9; ++y) {
            const vec3i at{x, y, 1};
            REQUIRE(a.grid().matter_at(at) == b.grid().matter_at(at));
            REQUIRE(a.grid().get_state(at) == b.grid().get_state(at));
        }
    }
    for (int32 x = -1; x <= 0; ++x) {
        const auto* first  = a.grid().find_chunk({x, 0, 0});
        const auto* second = b.grid().find_chunk({x, 0, 0});
        REQUIRE(first);
        REQUIRE(second);
        CHECK(first->activity() == second->activity());
    }
}
}  // namespace

TEST_CASE(
    "cell simulation falls once per period and wakes across negative chunk seams", "[world][cells]"
) {
    cell_world host;
    auto& grid = host.grid();
    host.place({-1, 62, 1}, support);
    host.place({-1, 64, 1}, grain, voxel_state{13});
    const auto cursor = grid.edit_serial();
    host.advance(11);
    CHECK(host.sim().stats().jobs == 0);
    host.advance(1);
    const auto changes = grid.edits_since(cursor);
    REQUIRE(changes);
    REQUIRE(changes->size() == 1);
    const auto& batch = changes->front();
    REQUIRE(batch.tick == 12);
    REQUIRE(batch.moves.size() == 1);
    CHECK(batch.moves.front() == cell_move{{-1, 64, 1}, {-1, 63, 1}, grain, voxel_state{13}});
    CHECK(batch.cells.size() == 2);
    CHECK(grid.matter_at({-1, 64, 1}).is_empty());
    CHECK(grid.get_state({-1, 64, 1}) == voxel_state{});
    CHECK(grid.get_state({-1, 63, 1}) == voxel_state{13});
    CHECK(grid.find_chunk({-1, 1, 0})->activity().none());
    const auto resting = grid.edit_serial();
    host.advance(12);
    REQUIRE(grid.find_chunk({-1, 0, 0})->activity().none());
    const auto slept = grid.edits_since(resting);
    REQUIRE(slept);
    REQUIRE(slept->size() == 1);
    CHECK(slept->front().cells.empty());
    REQUIRE(slept->front().chunks.size() == 1);
    CHECK(slept->front().chunks[0].activity);
    const auto idle = host.sim().stats();
    host.advance(24);
    CHECK(host.sim().stats().jobs == idle.jobs);
    CHECK(host.sim().stats().pages == idle.pages);
    host.place({-1, 62, 1}, {});
    CHECK(grid.find_chunk({-1, 0, 0})->activity().any());
    host.advance(12);
    CHECK(grid.matter_at({-1, 62, 1}) == grain);
    CHECK(host.sim().stats().moves == 2);
}

TEST_CASE(
    "cell simulation parks unknown destinations without advancing or polling", "[world][cells]"
) {
    cell_world host;
    auto& grid = host.grid();
    grid.register_column({0, 0}, {-1});
    host.place({1, 0, 1}, grain);
    host.advance(12);
    REQUIRE(grid.chunk_kind({0, -1, 0}) == world_chunk_kind::unknown);
    CHECK(grid.matter_at({1, 0, 1}) == grain);
    CHECK(grid.find_chunk({0, 0, 0})->activity().any());
    const auto jobs = host.sim().stats().jobs;
    host.advance(12);
    CHECK(host.sim().stats().jobs == jobs);
    SECTION("removing a parked grain cancels its pending turn") {
        host.place({1, 0, 1}, {});
        CHECK(grid.find_chunk({0, 0, 0})->activity().none());
        return;
    }
    SECTION("a resolved level wakes the grain") {
        REQUIRE(grid.forget_record({0, -1, 0}));
        host.advance(12);
        CHECK(grid.matter_at({1, -1, 1}) == grain);
        CHECK(host.sim().stats().moves == 1);
    }
}

TEST_CASE(
    "cell simulation uses material periods and handles several internal ticks per frame",
    "[world][cells]"
) {
    const std::array definitions{material_def{
        .id      = material_id{201},
        .name    = "quick",
        .physics = {
            .kind = physical_class::granular, .period_ticks = 2, .rule = cell_rule::fall_down
        }
    }};
    const voxel_catalog catalog{{}, definitions};
    cell_world host{1, catalog};
    const voxel quick{color_ids::gray[7], material_id{201}};
    host.place({0, 6, 1}, grain);
    SECTION("a new material replaces the old deadline") {
        host.advance(1);
        host.place({0, 6, 1}, quick);
        host.advance(1);
        CHECK(host.grid().matter_at({0, 5, 1}) == quick);
        return;
    }
    host.place({1, 6, 1}, quick);
    SECTION("overdue deadlines on one page share one snapshot") {
        host.sim().settings().enabled = false;
        host.advance(11);
        host.sim().settings().enabled = true;
        host.advance(1);
        CHECK(host.sim().stats().jobs == 1);
        CHECK(host.sim().stats().moves == 2);
        return;
    }
    SECTION("all ticks from the frame reach the same reader") {
        const auto start = host.grid().edit_serial();
        host.w.update(world::tick_seconds * 4.25F);
        const auto changes = host.grid().edits_since(start);
        REQUIRE(changes);
        REQUIRE(changes->size() == 2);
        CHECK((*changes)[0].tick == 2);
        CHECK((*changes)[1].tick == 4);
        CHECK(host.grid().matter_at({1, 4, 1}) == quick);
        CHECK(host.grid().matter_at({0, 6, 1}) == grain);
    }
}

TEST_CASE(
    "cancelled cells leave only live pages in the tick budget", "[world][cells]"
) {
    cell_world host;
    host.sim().settings().pages_per_tick = 1;
    host.place({1, 5, 1}, grain);
    for (int32 i = 0; i < 128; ++i) {
        host.place({9, 5, 1}, grain);
        host.place({9, 5, 1}, {});
    }
    host.advance(11);
    CHECK(host.sim().stats().ready_pages == 1);
    host.advance(1);
    CHECK(host.sim().stats().deferred_pages == 0);
    CHECK(host.sim().stats().jobs == 1);
    CHECK(host.sim().stats().moves == 1);
}

TEST_CASE(
    "cell simulation defers excess moves without letting any grain fall twice", "[world][cells]"
) {
    cell_world host;
    auto& limits          = host.sim().settings();
    limits.pages_per_tick = 1;
    limits.moves_per_tick = 2;
    for (const int32 x : {9, 2, 1, 0}) {
        host.place({x, 5, 1}, grain);
    }
    host.advance(12);
    CHECK(host.sim().stats().moves == 2);
    CHECK(host.sim().stats().deferred_pages >= 1);
    host.advance(2);
    CHECK(host.sim().stats().moves == 4);
    for (const int32 x : {9, 2, 1, 0}) {
        CHECK(host.grid().matter_at({x, 4, 1}) == grain);
        CHECK(host.grid().matter_at({x, 3, 1}).is_empty());
    }
}

TEST_CASE(
    "the world edit stream includes direct cover edits and ignores duplicates", "[world][cells]"
) {
    cell_world host;
    host.place({2, 3, 2}, support);
    auto& grid        = host.grid();
    const auto cursor = grid.edit_serial();
    REQUIRE(grid.plant_cover({2, 4, 2}, 1));
    REQUIRE(grid.plant_cover({2, 4, 2}, 1));
    grid.clear_cell({2, 4, 2});
    const auto edits = grid.edits_since(cursor);
    REQUIRE(edits);
    REQUIRE(edits->size() == 2);
    REQUIRE(edits->front().cover.size() == 1);
    CHECK(edits->front().cover.front().after == 1);
    REQUIRE(edits->back().cover.size() == 1);
    CHECK(edits->back().cover.front().before == 1);
    CHECK(edits->back().cover.front().after == 0);
}

TEST_CASE(
    "cell simulation retries a busy transaction without losing activity", "[world][cells]"
) {
    cell_world host;
    host.place({1, 4, 1}, grain);
    host.advance(11);
    const auto cursor = host.grid().edit_serial();
    {
        auto lock = host.grid().begin_edit();
        REQUIRE(lock);
        host.advance(1);
        CHECK(host.grid().edit_serial() == cursor);
        CHECK(host.sim().stats().retries == 1);
    }
    host.advance(1);
    CHECK(host.sim().stats().moves == 1);
    CHECK(host.grid().matter_at({1, 3, 1}) == grain);
}

TEST_CASE(
    "cell simulation agrees across worker counts and a guest receiving final values",
    "[world][cells]"
) {
    cell_world server{1};
    cell_world parallel{4};
    cell_world guest{1};
    guest.sim().settings().enabled = false;
    const auto start               = server.grid().edit_serial();
    for (int32 i = -12; i <= 12; ++i) {
        for (auto* host : {&server, &parallel}) {
            const auto x = host == &server ? i : -i;
            host->place({x, 4, 1}, support);
            host->place({x, 6, 1}, grain, voxel_state{static_cast<uint8>(x + 24)});
        }
    }
    for (int32 step = 0; step < 2; ++step) {
        for (auto* host : {&server, &parallel}) {
            if (step == 1) {
                for (int32 x = -12; x <= 12; ++x) {
                    host->place({x, 4, 1}, {});
                }
            }
        }
        const auto a = server.grid().edit_serial();
        const auto b = parallel.grid().edit_serial();
        server.advance(12);
        parallel.advance(12);
        const auto first  = server.grid().edits_since(a);
        const auto second = parallel.grid().edits_since(b);
        REQUIRE(first);
        REQUIRE(second);
        REQUIRE(first->size() == 1);
        REQUIRE(second->size() == 1);
        CHECK(first->front().moves.size() == 25);
        CHECK(first->front().moves == second->front().moves);
        CHECK(first->front().cells == second->front().cells);
        require_equal(server, parallel);
    }
    const auto changes = server.grid().edits_since(start);
    REQUIRE(changes);
    std::map<std::tuple<int32, int32, int32>, cell_delta> latest;
    std::map<int32, cell_activity> activity;
    for (const auto& batch : *changes) {
        for (const auto& delta : batch.cells) {
            const auto p = delta.cell;
            latest.insert_or_assign({p.x, p.y, p.z}, delta);
        }
        for (const auto& part : batch.chunks) {
            if (part.activity) {
                activity[part.coord.x] = part.active_pages;
            }
        }
    }
    REQUIRE(latest.size() == 75);
    auto apply = guest.grid().begin_edit();
    REQUIRE(apply);
    for (const auto& delta : latest | std::views::values) {
        REQUIRE(apply->set_voxel(delta.cell, delta.after));
        REQUIRE(apply->set_state(delta.cell, delta.after_state));
    }
    REQUIRE(apply->commit());
    REQUIRE(activity.size() == 2);
    for (const auto& [x, mask] : activity) {
        auto* held = guest.grid().get_chunk({x, 0, 0});
        REQUIRE(held);
        held->set_activity(mask);
    }
    guest.advance(12);
    require_equal(server, guest);
    CHECK(guest.sim().stats().jobs == 0);
}

TEST_CASE(
    "the world edit stream publishes only successful effective changes to independent readers",
    "[world][cells]"
) {
    cell_world host;
    auto& grid = host.grid();
    host.place({1, 4, 1}, support);
    const auto old = grid.edit_serial();
    {
        auto failed = grid.begin_edit();
        REQUIRE(failed);
        REQUIRE(failed->set_voxel({1, 4, 1}, grain));
        REQUIRE_FALSE(failed->set_voxel({256, 4, 1}, grain));
        CHECK_FALSE(failed->commit());
    }
    host.place({1, 4, 1}, support);
    CHECK(grid.edit_serial() == old);
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({1, 4, 1}, grain));
    REQUIRE(edit->set_voxel({1, 4, 1}, support));
    REQUIRE(edit->set_state({1, 4, 1}, voxel_state{8}));
    REQUIRE(edit->set_cover({1, 5, 1}, 2));
    REQUIRE(edit->commit());
    for (int32 reader = 0; reader < 2; ++reader) {
        const auto received = grid.edits_since(old);
        REQUIRE(received);
        REQUIRE(received->size() == 1);
        const auto& batch = received->front();
        REQUIRE(batch.cells.size() == 1);
        CHECK(batch.cells.front() == cell_delta{{1, 4, 1}, support, support, {}, voxel_state{8}});
        REQUIRE(batch.cover.size() == 1);
        CHECK(batch.cover.front().after == 2);
        CHECK(batch.moves.empty());
        CHECK(batch.chunks[0].occupancy_serial == 0);
    }
}
