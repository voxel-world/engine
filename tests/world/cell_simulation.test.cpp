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
        sim().settings().stagger = false;
        auto& host               = w.system<world_grid_system>();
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
        for (std::size_t page = 0; page < first->activity().size(); ++page) {
            if (first->activity()[page]) {
                REQUIRE(first->active_cells(page));
                REQUIRE(second->active_cells(page));
                CHECK(*first->active_cells(page) == *second->active_cells(page));
            }
        }
    }
}

auto moving_at(
    const world_grid& grid, vec3i at
) -> moving_cell {
    const auto moving = grid.moving_cells();
    const auto found =
        std::ranges::find(moving, at, [](const moving_cell& item) { return item.move.to; });
    REQUIRE(found != moving.end());
    return *found;
}

auto step_flights(
    cell_world& host, int32 rest
) -> void {
    const auto before = host.sim().stats();
    const auto moving = host.grid().moving_cells();
    const std::vector<moving_cell> previous{moving.begin(), moving.end()};
    host.advance(1);
    const auto tick    = host.w.tick_count();
    const auto current = host.grid().moving_cells();
    const auto& limits = host.sim().settings();
    const auto& after  = host.sim().stats();
    REQUIRE(after.moves - before.moves <= limits.moves_per_tick);
    REQUIRE(after.pages - before.pages <= limits.pages_per_tick);
    REQUIRE(after.checks - before.checks <= limits.checks_per_tick);
    REQUIRE(after.starts - before.starts <= limits.starts_per_tick);
    REQUIRE(after.late_moves == 0);

    uint64 continued  = 0;
    std::size_t slept = 0;
    for (const auto& flight : previous) {
        const auto found = std::ranges::find(current, flight.id, &moving_cell::id);
        REQUIRE(flight.next_tick >= tick);
        if (flight.next_tick == tick && flight.move.to.y == rest) {
            REQUIRE(found == current.end());
            REQUIRE(host.grid().matter_at(flight.move.to) == grain);
            ++slept;
            continue;
        }
        REQUIRE(found != current.end());
        REQUIRE(found->origin == flight.origin);
        if (flight.next_tick == tick) {
            REQUIRE(found->tick == tick);
            REQUIRE(found->move.from == flight.move.to);
            REQUIRE(found->move.to == flight.move.to - vec3i{0, 1, 0});
            ++continued;
        } else {
            REQUIRE(found->tick == flight.tick);
            REQUIRE(found->next_tick == flight.next_tick);
            REQUIRE(found->move == flight.move);
        }
    }
    const auto starts = after.starts - before.starts;
    REQUIRE(after.moves - before.moves == continued + starts);
    REQUIRE(current.size() == previous.size() - slept + starts);
    for (const auto& flight : current) {
        REQUIRE(flight.next_tick >= flight.tick + 3);
        REQUIRE(flight.next_tick > tick);
        REQUIRE(host.grid().matter_at(flight.move.to) == grain);
    }
}
}  // namespace

TEST_CASE(
    "one falling grain keeps its identity and reuses stationary terrain until sleep",
    "[world][cells][motion]"
) {
    cell_world host;
    auto& grid = host.grid();
    constexpr vec3i origin{2, 7, 4};
    constexpr vec3i floor{2, 3, 4};
    constexpr vec3i down{0, -1, 0};
    constexpr voxel_state marker{31};
    host.place(floor, support);
    host.place(origin, grain, marker);
    REQUIRE(grid.moving_cells().empty());
    const auto* held = grid.find_chunk({});
    REQUIRE(held);
    const auto& volume = *held->get_volume();
    CHECK(volume.stationary_voxels().voxel_at(origin) == grain);

    host.advance(3);
    const auto first = moving_at(grid, origin + down);
    REQUIRE(first.id != 0);
    const auto surface = volume.stationary_revision();
    REQUIRE(surface != 0);
    const auto stationary = volume.stationary_snapshot();
    REQUIRE(stationary);
    const auto snapshot = held->get_model().snapshot();
    REQUIRE(snapshot);
    const auto initial_revision = snapshot->read().revision();
    for (int32 step = 1; step <= 3; ++step) {
        if (step > 1) {
            host.advance(3);
            CHECK(volume.read_voxels().revision() != initial_revision);
            CHECK_FALSE(
                std::ranges::contains(host.w.changed<model_component>(), held->get_entity())
            );
        }
        REQUIRE(grid.moving_cells().size() == 1);
        const vec3i at     = origin + down * step;
        const auto current = moving_at(grid, at);
        CHECK(current.id == first.id);
        CHECK(current.tick == static_cast<uint64>(3 * step));
        CHECK(current.next_tick == current.tick + 3);
        CHECK(current.origin == origin);
        CHECK(current.move == cell_move{at - down, at, grain, marker});
        CHECK(grid.matter_at(at) == grain);
        CHECK(volume.read_voxels().voxel_at(at) == grain);
        CHECK(volume.read_voxels().state_at(at) == marker);
        CHECK(volume.read_voxels().voxel_at(at - down).is_empty());
        CHECK(volume.stationary_revision() == surface);
        CHECK(volume.stationary_snapshot() == stationary);
        CHECK(volume.stationary_voxels().voxel_at(at).is_empty());
        CHECK(volume.stationary_voxels().voxel_at(origin).is_empty());
        CHECK(volume.stationary_voxels().voxel_at(floor) == support);
    }

    const auto occupancy = grid.occupancy_serial();
    const auto serial    = grid.edit_serial();
    host.advance(3);
    CHECK(grid.occupancy_serial() == occupancy);
    const auto edits = grid.edits_since(serial);
    REQUIRE(edits);
    REQUIRE_FALSE(edits->empty());
    CHECK(std::ranges::any_of(edits->front().chunks, &chunk_delta::settled));
    CHECK(grid.moving_cells().empty());
    CHECK(held->activity().none());
    CHECK(volume.stationary_revision() == 0);
    CHECK(volume.stationary_voxels().voxel_at(floor - down) == grain);
    CHECK(volume.stationary_voxels().state_at(floor - down) == marker);
    CHECK(volume.stationary_voxels().voxel_at(floor) == support);
    CHECK(stationary->read().voxel_at(floor - down).is_empty());
    CHECK(snapshot->read().voxel_at(origin + down) == grain);
    CHECK(snapshot->read().state_at(origin + down) == marker);
}

TEST_CASE(
    "staggered departures and landings preserve stationary snapshots and leave no flight trails",
    "[world][cells][motion]"
) {
    cell_world host;
    host.sim().settings().starts_per_tick = 1;
    auto& grid                            = host.grid();
    constexpr vec3i coord{-1, 0, 0};
    constexpr vec3i base = coord * chunk::size;
    constexpr vec3i first{-7, 4, 1};
    constexpr vec3i second{-5, 5, 1};
    constexpr vec3i third{-3, 7, 1};
    constexpr vec3i down{0, -1, 0};
    constexpr vec3i added{-4, 4, 4};
    host.place(first + down * 2, support);
    host.place(second + down * 3, support);
    host.place(third + down * 6, support);
    host.place(first, grain, voxel_state{11});
    host.place(second, grain, voxel_state{22});
    host.place(third, grain, voxel_state{33});
    const auto* held = grid.find_chunk(coord);
    REQUIRE(held);
    const auto& volume       = *held->get_volume();
    auto cursor              = grid.edit_serial();
    const auto check_surface = [&](std::initializer_list<vec3i> expected) -> void {
        CAPTURE(host.w.tick_count());
        const auto edits = grid.edits_since(cursor);
        REQUIRE(edits);
        REQUIRE(edits->size() == 1);
        REQUIRE(edits->front().chunks.size() == 1);
        const auto& change = edits->front().chunks.front();
        CHECK(change.coord == coord);
        CHECK(std::ranges::equal(change.surface_cells, expected));
        cursor          = grid.edit_serial();
        const auto view = volume.stationary_voxels();
        for (const auto& flight : grid.moving_cells()) {
            for (auto at = flight.origin; at.y >= flight.move.to.y; at += down) {
                CHECK(view.voxel_at(at - base).is_empty());
                CHECK(view.state_at(at - base) == voxel_state{});
            }
        }
    };
    const auto check_stationary = [&](vec3i at, voxel value, voxel_state state) -> void {
        CHECK(grid.matter_at(at) == value);
        CHECK(grid.get_state(at) == state);
        CHECK(volume.stationary_voxels().voxel_at(at - base) == value);
        CHECK(volume.stationary_voxels().state_at(at - base) == state);
    };

    host.advance(3);
    check_surface({first});
    auto previous = volume.stationary_snapshot();
    REQUIRE(previous);
    host.advance(1);
    check_surface({second});
    host.advance(1);
    check_surface({third});
    REQUIRE(grid.moving_cells().size() == 3);
    host.advance(1);
    check_surface({first + down});
    check_stationary(first + down, grain, voxel_state{11});
    host.place(added, support, voxel_state{44});
    check_surface({});
    check_stationary(added, support, voxel_state{44});
    CHECK(previous->read().voxel_at(first + down - base).is_empty());
    CHECK(previous->read().voxel_at(second - base) == grain);
    CHECK(previous->read().state_at(second - base) == voxel_state{22});
    CHECK(previous->read().voxel_at(third - base) == grain);
    CHECK(previous->read().state_at(third - base) == voxel_state{33});
    CHECK(previous->read().voxel_at(added - base).is_empty());
    previous.reset();

    host.advance(1);
    check_surface({});
    host.advance(1);
    check_surface({});
    host.advance(2);
    check_surface({second + down * 2});
    check_stationary(second + down * 2, grain, voxel_state{22});
    check_stationary(first + down, grain, voxel_state{11});
    check_stationary(added, support, voxel_state{44});
    REQUIRE(grid.moving_cells().size() == 1);
    for (const int32 ticks : {1, 3, 3}) {
        host.advance(ticks);
        check_surface({});
    }
    host.advance(3);
    check_surface({third + down * 5});
    CHECK(grid.moving_cells().empty());
    CHECK_FALSE(volume.stationary_snapshot());
    check_stationary(first + down, grain, voxel_state{11});
    check_stationary(second + down * 2, grain, voxel_state{22});
    check_stationary(third + down * 5, grain, voxel_state{33});
    check_stationary(added, support, voxel_state{44});
}

TEST_CASE(
    "a grain settles when a move across the seam immediately wakes it again",
    "[world][cells][motion]"
) {
    cell_world host;
    auto& grid = host.grid();
    constexpr vec3i left{-1, 0, 0};
    constexpr vec3i rest{-1, 2, 1};
    host.place({-1, 1, 1}, support);
    host.place({-1, 3, 1}, grain);
    host.place({0, 4, 1}, grain);
    host.advance(3);
    const auto first = moving_at(grid, rest);
    const auto* held = grid.find_chunk(left);
    REQUIRE(held);
    const auto& volume = *held->get_volume();
    REQUIRE(volume.stationary_snapshot());
    const auto serial = grid.edit_serial();
    host.advance(3);
    const auto edits = grid.edits_since(serial);
    REQUIRE(edits);
    REQUIRE_FALSE(edits->empty());
    const auto& changes = edits->front().chunks;
    const auto landed   = std::ranges::find(changes, left, &chunk_delta::coord);
    REQUIRE(landed != changes.end());
    CHECK(landed->settled);
    CHECK(held->activity().any());
    CHECK_FALSE(volume.stationary_snapshot());
    CHECK(volume.stationary_voxels().voxel_at({63, 2, 1}) == grain);
    REQUIRE(grid.moving_cells().size() == 1);
    CHECK(moving_at(grid, {0, 2, 1}).id != first.id);
    host.advance(6);
    CHECK(held->activity().none());
    CHECK(grid.matter_at(rest) == grain);
}

TEST_CASE(
    "a moving grain crosses the chunk seam once and closes it only after landing",
    "[world][cells][motion]"
) {
    cell_world host;
    auto& grid = host.grid();
    constexpr vec3i origin{-1, 65, 1};
    constexpr vec3i seam{-1, 64, 1};
    constexpr vec3i final_cell{-1, 63, 1};
    constexpr auto below = spatial::cube::face::neg_y;
    constexpr auto above = spatial::cube::face::pos_y;
    host.place({-1, 62, 1}, support);
    host.place(origin, grain, voxel_state{22});
    const auto* upper = grid.find_chunk({-1, 1, 0});
    const auto* lower = grid.find_chunk({-1, 0, 0});
    REQUIRE(upper);
    REQUIRE(lower);
    const auto& top    = *upper->get_volume();
    const auto& bottom = *lower->get_volume();
    host.advance(3);
    const auto first = moving_at(grid, seam);
    CHECK(top.stationary_voxels().voxel_at({63, 0, 1}).is_empty());
    REQUIRE(bottom.has_boundary_slice(above));
    CHECK_FALSE(bottom.is_boundary_solid(above, 63, 63, 1));
    host.advance(3);
    REQUIRE(grid.moving_cells().size() == 1);
    const auto crossed = moving_at(grid, final_cell);
    CHECK(crossed.id == first.id);
    CHECK(crossed.origin == origin);
    CHECK(crossed.move == cell_move{seam, final_cell, grain, voxel_state{22}});
    CHECK(top.stationary_revision() == 0);
    CHECK(bottom.stationary_revision() != 0);
    CHECK(top.read_voxels().voxel_at({63, 0, 1}).is_empty());
    CHECK(bottom.read_voxels().voxel_at({63, 63, 1}) == grain);
    CHECK(bottom.stationary_voxels().voxel_at({63, 63, 1}).is_empty());
    REQUIRE(top.has_boundary_slice(below));
    CHECK_FALSE(top.is_boundary_solid(below, 63, 0, 1));

    host.advance(3);
    CHECK(grid.moving_cells().empty());
    CHECK(bottom.stationary_revision() == 0);
    CHECK(bottom.stationary_voxels().voxel_at({63, 63, 1}) == grain);
    REQUIRE(top.has_boundary_slice(below));
    CHECK(top.is_boundary_solid(below, 63, 0, 1));
}

TEST_CASE(
    "edits and unloading keep motion slots consistent with authoritative cells",
    "[world][cells][motion]"
) {
    cell_world host;
    auto& grid = host.grid();
    constexpr vec3i left{1, 6, 1};
    constexpr vec3i right{4, 6, 1};
    constexpr vec3i up{0, 1, 0};
    host.place(left + up, grain, voxel_state{5});
    host.place(right + up, grain);
    host.advance(3);
    const auto a = moving_at(grid, left);
    const auto b = moving_at(grid, right);
    REQUIRE(a.id != b.id);
    const auto* held = grid.find_chunk({});
    REQUIRE(held);
    const auto& volume  = *held->get_volume();
    const auto original = volume.stationary_revision();
    REQUIRE(original != 0);
    SECTION("removing one grain keeps the relocated slot and replacing the last clears motion") {
        grid.clear_cell(left);
        REQUIRE(grid.moving_cells().size() == 1);
        CHECK(moving_at(grid, right).id == b.id);
        CHECK(grid.matter_at(left).is_empty());
        CHECK(volume.stationary_voxels().voxel_at(left).is_empty());
        CHECK(volume.stationary_voxels().voxel_at(right).is_empty());
        host.advance(3);
        CHECK(moving_at(grid, right - up).id == b.id);
        host.place(right - up, support);
        CHECK(grid.moving_cells().empty());
        CHECK(volume.stationary_revision() == 0);
        CHECK(volume.stationary_voxels().voxel_at(right - up) == support);
        host.advance(3);
        CHECK(grid.matter_at(right - up) == support);
        CHECK(grid.moving_cells().empty());
    }
    SECTION("an aborted removal changes neither snapshot nor motion") {
        auto edit = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(left, {}));
        edit->abort();
        CHECK(moving_at(grid, left).id == a.id);
        CHECK(moving_at(grid, right).id == b.id);
        CHECK(volume.stationary_revision() == original);
    }
    SECTION("changing a grain's state and colour preserves its flight") {
        grid.set_state(left, voxel_state{44});
        const auto changed = moving_at(grid, left);
        CHECK(changed.id == a.id);
        CHECK(changed.move.state == voxel_state{44});
        CHECK(volume.stationary_voxels().voxel_at(left).is_empty());
        const voxel tinted{color_ids::amber[3], grain.material};
        host.place(left, tinted, voxel_state{45});
        CHECK(moving_at(grid, left).id == a.id);
        CHECK(moving_at(grid, left).move.value == tinted);
        CHECK(volume.stationary_voxels().voxel_at(left).is_empty());
        host.advance(3);
        const auto next = moving_at(grid, left - up);
        CHECK(next.id == a.id);
        CHECK(next.move == cell_move{left, left - up, tinted, voxel_state{45}});
    }
    SECTION("a new support stops only its own grain while another keeps falling") {
        host.place(left - up, support);
        CHECK(volume.stationary_revision() != original);
        CHECK(volume.stationary_voxels().voxel_at(left - up) == support);
        CHECK(volume.stationary_voxels().voxel_at(left).is_empty());
        const auto changed = volume.stationary_revision();
        host.advance(3);
        REQUIRE(grid.moving_cells().size() == 1);
        CHECK(moving_at(grid, right - up).id == b.id);
        CHECK(volume.stationary_revision() != changed);
        CHECK(volume.stationary_voxels().voxel_at(left) == grain);
        CHECK(volume.stationary_voxels().state_at(left) == voxel_state{5});
        CHECK(volume.stationary_voxels().voxel_at(right - up).is_empty());
        CHECK(volume.read_voxels().voxel_at(right - up) == grain);
    }
    SECTION("unloading discards motion but keeps the real voxels and their state") {
        const auto retired = grid.unload_chunk({});
        REQUIRE(retired);
        CHECK(grid.moving_cells().empty());
        CHECK(retired->get_volume()->stationary_revision() == 0);
        CHECK(retired->get_volume()->read_voxels().voxel_at(left) == grain);
        CHECK(retired->get_volume()->read_voxels().state_at(left) == voxel_state{5});
        CHECK(retired->get_volume()->read_voxels().voxel_at(right) == grain);
        CHECK(retired->activity().any());
        const auto jobs = host.sim().stats().jobs;
        host.advance(3);
        CHECK(host.sim().stats().jobs == jobs);
    }
}

TEST_CASE(
    "cell simulation falls once per period and wakes across negative chunk seams", "[world][cells]"
) {
    cell_world host;
    auto& grid = host.grid();
    host.place({-1, 62, 1}, support);
    host.place({-1, 64, 1}, grain, voxel_state{13});
    const auto cursor = grid.edit_serial();
    host.advance(2);
    CHECK(host.sim().stats().jobs == 0);
    host.advance(1);
    const auto changes = grid.edits_since(cursor);
    REQUIRE(changes);
    REQUIRE(changes->size() == 1);
    const auto& batch = changes->front();
    REQUIRE(batch.tick == 3);
    REQUIRE(batch.moves.size() == 1);
    CHECK(batch.moves.front() == cell_move{{-1, 64, 1}, {-1, 63, 1}, grain, voxel_state{13}});
    CHECK(batch.cells.size() == 2);
    CHECK(grid.matter_at({-1, 64, 1}).is_empty());
    CHECK(grid.get_state({-1, 64, 1}) == voxel_state{});
    CHECK(grid.get_state({-1, 63, 1}) == voxel_state{13});
    CHECK(grid.find_chunk({-1, 1, 0})->activity().none());
    const auto resting = grid.edit_serial();
    host.advance(3);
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
    host.advance(3);
    CHECK(grid.matter_at({-1, 62, 1}) == grain);
    CHECK(host.sim().stats().moves == 2);
}

TEST_CASE(
    "a busy destination rolls back every simultaneous seam crossing until retry",
    "[world][cells][motion]"
) {
    cell_world host;
    auto& grid = host.grid();
    host.place({0, 62, 2}, support);
    std::vector<cell_move> expected;
    for (int32 x = -6; x < 6; ++x) {
        const voxel_state state{static_cast<uint8>(x + 6)};
        const vec3i from{x, 64, 2};
        host.place(from, grain, state);
        expected.push_back({from, from - vec3i{0, 1, 0}, grain, state});
    }
    host.advance(2);
    REQUIRE(grid.chunk_kind({-1, 0, 0}) == world_chunk_kind::air);
    const auto* lower = grid.find_chunk({});
    REQUIRE(lower);
    auto busy = host.w.system<model_system>().begin_transaction_edit(lower->get_entity());
    REQUIRE(busy);
    const auto cursor    = grid.edit_serial();
    const auto occupancy = grid.occupancy_serial();
    host.advance(1);
    REQUIRE(host.sim().stats().retries == 1);
    CHECK(host.sim().stats().moves == 0);
    CHECK(grid.edit_serial() == cursor);
    CHECK(grid.occupancy_serial() == occupancy);
    CHECK(grid.moving_cells().empty());
    CHECK_FALSE(grid.find_chunk({-1, 0, 0}));
    for (const auto& move : expected) {
        CHECK(grid.matter_at(move.from) == move.value);
        CHECK(grid.get_state(move.from) == move.state);
        CHECK(grid.matter_at(move.to).is_empty());
        CHECK(grid.get_state(move.to) == voxel_state{});
    }

    busy->abort();
    host.advance(1);
    const auto edits = grid.edits_since(cursor);
    REQUIRE(edits);
    REQUIRE(edits->size() == 1);
    const auto& batch = edits->front();
    REQUIRE(batch.moves.size() == expected.size());
    CHECK(batch.cells.size() == 2 * expected.size());
    CHECK(grid.moving_cells().size() == expected.size());
    for (const auto& move : expected) {
        CHECK(std::ranges::contains(batch.moves, move));
        CHECK(grid.matter_at(move.from).is_empty());
        CHECK(grid.get_state(move.from) == voxel_state{});
        CHECK(grid.matter_at(move.to) == move.value);
        CHECK(grid.get_state(move.to) == move.state);
        CHECK(moving_at(grid, move.to).move == move);
    }
}

TEST_CASE(
    "a falling grain clears cover owned below the chunk seam only when its move commits",
    "[world][cells][cover]"
) {
    cell_world host;
    auto& grid = host.grid();
    constexpr vec3i lower{0, 0, 0};
    constexpr vec3i upper{0, 1, 0};
    constexpr vec3i base{2, 63, 3};
    constexpr vec3i to{2, 64, 3};
    constexpr vec3i from{2, 65, 3};
    constexpr uint8 form = 5;
    host.place(base, support);
    host.place(from, grain);
    REQUIRE(grid.plant_cover(to, form));
    REQUIRE(grid.read_cover(lower).size() == 1);
    REQUIRE(grid.read_cover(upper).empty());
    REQUIRE(grid.cover_at(to) == form);
    host.advance(2);
    const auto cursor = grid.edit_serial();
    const auto* held  = grid.find_chunk(upper);
    REQUIRE(held);
    auto busy = host.w.system<model_system>().begin_transaction_edit(held->get_entity());
    REQUIRE(busy);
    host.advance(1);
    REQUIRE(host.sim().stats().retries == 1);
    CHECK(grid.edit_serial() == cursor);
    CHECK(grid.matter_at(from) == grain);
    CHECK(grid.matter_at(to).is_empty());
    CHECK(grid.cover_at(to) == form);
    CHECK(grid.read_cover(lower).size() == 1);

    busy->abort();
    host.advance(1);
    CHECK(grid.matter_at(from).is_empty());
    CHECK(grid.matter_at(to) == grain);
    CHECK(grid.matter_at(base) == support);
    CHECK(grid.cover_at(to) == 0);
    CHECK(grid.read_cover(lower).empty());
    CHECK(grid.read_cover(upper).empty());
    const auto edits = grid.edits_since(cursor);
    REQUIRE(edits);
    REQUIRE(edits->size() == 1);
    const auto& batch = edits->front();
    REQUIRE(batch.moves.size() == 1);
    CHECK(batch.moves.front() == cell_move{from, to, grain, {}});
    REQUIRE(batch.cover.size() == 1);
    CHECK(batch.cover.front().cell == to);
    CHECK(batch.cover.front().before == form);
    CHECK(batch.cover.front().after == 0);
    REQUIRE(batch.chunks.size() == 2);
    const auto terrain = std::ranges::find(batch.chunks, upper, &chunk_delta::coord);
    const auto flora   = std::ranges::find(batch.chunks, lower, &chunk_delta::coord);
    REQUIRE(terrain != batch.chunks.end());
    REQUIRE(flora != batch.chunks.end());
    CHECK(batch.cells_of(*terrain).size() == 2);
    CHECK(batch.cells_of(*flora).empty());
}

TEST_CASE(
    "a large edit wakes only face neighbours across all page and chunk seams",
    "[world][cells][budget]"
) {
    cell_world host;
    auto& grid = host.grid();
    auto draft = content::model_draft::create(vec3i{chunk::size}).value();
    REQUIRE(draft.fill(grain));
    const auto model = host.w.system<model_system>().publish_static(std::move(draft));
    REQUIRE(model);
    const auto place = [&](vec3i coord) -> void {
        const vec2i column{coord.x, coord.z};
        if (!grid.has_column(column)) {
            grid.register_column(column, {});
        }
        const auto* held = grid.place_chunk(coord, std::make_shared<content::chunk_volume>(*model));
        REQUIRE(held);
        REQUIRE(held->activity().none());
    };
    place({});
    for (const auto side : spatial::cube::face_offsets) {
        place(side);
    }

    const auto cursor = grid.edit_serial();
    auto edit         = grid.begin_edit();
    REQUIRE(edit);
    std::vector<vec3i> expected;
    for (const int32 edge : {0, 15, 24, 39, 48, 63}) {
        for (const auto at : {vec3i{edge, 35, 35}, vec3i{35, edge, 35}, vec3i{35, 35, edge}}) {
            REQUIRE(edit->set_voxel(at, {}));
            for (const auto side : spatial::cube::face_offsets) {
                expected.push_back(at + side);
            }
        }
    }
    REQUIRE(edit->commit());
    const auto edits = grid.edits_since(cursor);
    REQUIRE(edits);
    REQUIRE(edits->size() == 1);
    REQUIRE(edits->front().cells.size() == 18);
    REQUIRE(edits->front().chunks.size() == 7);
    const auto offset = [](int32 bit) -> vec3i { return {bit % 8, bit / 64, (bit / 8) % 8}; };
    for (const auto& part : edits->front().chunks) {
        const auto* held = grid.find_chunk(part.coord);
        REQUIRE(held);
        CHECK(held->activity().count() == part.active_cells.size());
        for (const auto& page : part.active_cells) {
            REQUIRE(held->active_cells(page.page));
            CHECK(*held->active_cells(page.page) == page.cells);
            const auto base = part.coord * chunk::size + offset(page.page) * 8;
            for (int32 bit = 0; bit < 512; ++bit) {
                if (page.cells[static_cast<std::size_t>(bit)]) {
                    const auto cell = base + offset(bit);
                    CAPTURE(cell.x, cell.y, cell.z);
                    CHECK(std::erase(expected, cell) == 1);
                }
            }
        }
    }
    CHECK(expected.empty());
}

TEST_CASE(
    "a buried granular chunk can record wakeups from a batch across the seam",
    "[world][cells][stone][budget]"
) {
    cell_world host;
    auto& grid = host.grid();
    grid.register_column({-1, 0}, {-2, -1, 0, 1});
    content::tile_directory hill;
    for (const vec2i column : {vec2i{0, 0}, vec2i{1, 0}, vec2i{0, 1}}) {
        auto& record = hill.column_of(*content::chunk_slot({column.x, 0, column.y}));
        for (int32 y = -2; y <= 1; ++y) {
            record.set_stone(y, column == vec2i{} && y == 0 ? grain : support);
        }
    }
    grid.set_tile_directory({}, hill);
    REQUIRE(grid.chunk_kind({0, -1, 0}) == world_chunk_kind::stone);
    REQUIRE(grid.chunk_kind({}) == world_chunk_kind::unknown);
    auto draft = content::model_draft::create(vec3i{chunk::size}).value();
    REQUIRE(draft.fill(grain));
    const auto model = host.w.system<model_system>().publish_static(std::move(draft));
    REQUIRE(model);
    auto* held = grid.place_chunk({}, std::make_shared<content::chunk_volume>(*model));
    REQUIRE(held);
    REQUIRE(held->activity().none());

    auto edit = grid.begin_edit();
    REQUIRE(edit);
    for (int32 x = 1; x <= 17; ++x) {
        REQUIRE(edit->set_voxel({x, -1, 1}, {}));
    }
    REQUIRE(edit->commit());
    REQUIRE(held->activity().count() == 3);
    host.advance(3);
    CHECK(host.sim().stats().starts == 17);
    for (int32 x = 1; x <= 17; ++x) {
        CHECK(grid.matter_at({x, -1, 1}) == grain);
    }
}

TEST_CASE(
    "a generated bridge waits for a local event then collapses one neighbour at a time",
    "[world][cells]"
) {
    cell_world host;
    auto& grid = host.grid();
    auto draft = content::model_draft::create(vec3i{chunk::size}).value();
    for (int32 x = 6; x <= 9; ++x) {
        REQUIRE(draft.set_voxel({x, 5, 1}, grain));
        REQUIRE(draft.set_voxel({x, 3, 1}, support));
    }
    REQUIRE(draft.set_voxel({6, 4, 1}, support));
    REQUIRE(draft.set_voxel({12, 5, 1}, grain));
    REQUIRE(draft.set_voxel({14, 5, 1}, voxel{color_ids::amber[9], material_ids::sand}));
    REQUIRE(draft.set_voxel({16, 5, 1}, voxel{color_ids::gray[5], material_ids::gravel}));
    const auto model = host.w.system<model_system>().publish_static(std::move(draft));
    REQUIRE(model);
    auto* held = grid.place_chunk({}, std::make_shared<content::chunk_volume>(*model));
    REQUIRE(held);
    grid.wake_cells({14, 5, 1}, {16, 5, 1});
    host.advance(6);
    REQUIRE(held->activity().none());
    CHECK(host.sim().stats().jobs == 0);

    int32 first     = 9;
    int32 direction = -1;
    int32 falls     = 3;
    SECTION("removing the only support starts the chain at that end") {
        host.place({6, 4, 1}, {});
        first     = 6;
        direction = 1;
        falls     = 4;
    }
    SECTION("a blast can wake a single grain without changing the terrain") {
        const auto cursor = grid.edit_serial();
        grid.wake_cells({9, 5, 1}, {9, 5, 1});
        grid.wake_cells({9, 5, 1}, {9, 5, 1});
        const auto edits = grid.edits_since(cursor);
        REQUIRE(edits);
        REQUIRE(edits->size() == 1);
        CHECK(edits->front().cells.empty());
        REQUIRE(edits->front().chunks.size() == 1);
        const auto& delta = edits->front().chunks.front();
        REQUIRE(delta.active_cells.size() == 1);
        CHECK(delta.active_cells.front().cells.count() == 1);
    }
    SECTION("an adjacent edit also wakes the unsupported end") {
        host.place({10, 5, 1}, support);
    }
    REQUIRE(held->activity().count() == 1);
    for (int32 n = 0; n < falls; ++n) {
        const int32 x = first + n * direction;
        host.advance(3);
        CHECK(host.sim().stats().moves == static_cast<uint64>(n + 1));
        CHECK(grid.matter_at({x, 5, 1}).is_empty());
        CHECK(grid.matter_at({x, 4, 1}) == grain);
        if (n + 1 < falls) {
            CHECK(grid.matter_at({x + direction, 5, 1}) == grain);
        }
    }
    host.advance(6);
    REQUIRE(held->activity().none());
    CHECK(grid.matter_at({12, 5, 1}) == grain);
    const auto jobs = host.sim().stats().jobs;
    host.advance(6);
    CHECK(host.sim().stats().jobs == jobs);
}

TEST_CASE(
    "staggered grains start within six ticks and keep their own period despite repeated wakes",
    "[world][cells]"
) {
    CHECK(cell_simulation_settings{}.stagger);
    cell_world server{1};
    cell_world parallel{4};
    server.sim().settings().stagger   = true;
    parallel.sim().settings().stagger = true;
    for (int32 x = -12; x <= 12; ++x) {
        server.place({x, 9, 1}, grain);
        parallel.place({-x, 9, 1}, grain);
    }
    std::array<uint64, 25> previous{};
    std::bitset<7> starts;
    for (uint64 tick = 1; tick <= 12; ++tick) {
        const auto a = server.grid().edit_serial();
        const auto b = parallel.grid().edit_serial();
        server.grid().wake_cells({-12, 0, 1}, {12, 9, 1});
        CHECK(server.grid().edit_serial() == a);
        server.advance(1);
        parallel.advance(1);
        const auto changes = server.grid().edits_since(a);
        const auto other   = parallel.grid().edits_since(b);
        REQUIRE(changes);
        REQUIRE(other);
        REQUIRE(changes->size() == other->size());
        for (std::size_t i = 0; i < changes->size(); ++i) {
            const auto& batch = (*changes)[i];
            CHECK(batch.moves == (*other)[i].moves);
            CHECK(batch.tick == tick);
            for (const auto& move : batch.moves) {
                auto& last = previous[static_cast<std::size_t>(move.from.x + 12)];
                if (last == 0) {
                    REQUIRE(tick <= 6);
                    starts.set(static_cast<std::size_t>(tick));
                } else {
                    CHECK(tick == last + 3);
                }
                last = tick;
            }
        }
        require_equal(server, parallel);
    }
    CHECK(starts.count() > 1);
    for (const auto last : previous) {
        CHECK(last >= 10);
    }
}

TEST_CASE(
    "staggered starts retain their spread after waiting for the check budget",
    "[world][cells][budget]"
) {
    cell_world host;
    auto& limits           = host.sim().settings();
    limits.stagger         = true;
    limits.checks_per_tick = 0;
    auto edit              = host.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({0, 7, 0}, {7, 7, 7}, grain) == 64);
    REQUIRE(edit->commit());
    host.advance(8);
    REQUIRE(host.sim().stats().starts == 0);

    limits.checks_per_tick = 64;
    host.advance(1);
    const auto first = host.sim().stats().starts;
    REQUIRE(first > 0);
    REQUIRE(first < 64);
    CHECK(host.sim().stats().deferred_pages == 1);
    host.advance(1);
    CHECK(host.sim().stats().starts == 64);
    host.advance(3);
    CHECK(host.sim().stats().moves == 128);
    CHECK(host.sim().stats().late_moves == 0);
}

TEST_CASE(
    "cell simulation parks unknown destinations without advancing or polling", "[world][cells]"
) {
    cell_world host;
    auto& grid = host.grid();
    grid.register_column({0, 0}, {-1});
    host.place({1, 0, 1}, grain);
    host.advance(3);
    REQUIRE(grid.chunk_kind({0, -1, 0}) == world_chunk_kind::unknown);
    CHECK(grid.matter_at({1, 0, 1}) == grain);
    CHECK(grid.find_chunk({0, 0, 0})->activity().any());
    const auto jobs = host.sim().stats().jobs;
    host.advance(3);
    CHECK(host.sim().stats().jobs == jobs);
    SECTION("removing a parked grain cancels its pending turn") {
        host.place({1, 0, 1}, {});
        CHECK(grid.find_chunk({0, 0, 0})->activity().none());
        return;
    }
    SECTION("a resolved level wakes the grain") {
        REQUIRE(grid.forget_record({0, -1, 0}));
        host.advance(3);
        CHECK(grid.matter_at({1, -1, 1}) == grain);
        CHECK(host.sim().stats().moves == 1);
    }
}

TEST_CASE(
    "parked grains with different periods both resume when the lower chunk becomes known",
    "[world][cells][budget][residency]"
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
    auto& limits          = host.sim().settings();
    limits.pages_per_tick = 2;
    limits.moves_per_tick = 2;
    auto& grid            = host.grid();
    grid.register_column({0, 0}, {-1});
    const voxel quick{color_ids::gray[7], material_id{201}};
    host.place({1, 1, 1}, quick);
    host.place({3, 1, 1}, grain);
    host.advance(2);
    REQUIRE(grid.matter_at({1, 0, 1}) == quick);
    host.advance(1);
    REQUIRE(grid.matter_at({3, 0, 1}) == grain);
    host.advance(3);
    REQUIRE(grid.chunk_kind({0, -1, 0}) == world_chunk_kind::unknown);
    REQUIRE(host.sim().stats().moves == 2);
    REQUIRE(grid.matter_at({1, 0, 1}) == quick);
    REQUIRE(grid.matter_at({3, 0, 1}) == grain);

    REQUIRE(grid.forget_record({0, -1, 0}));
    const auto cursor = grid.edit_serial();
    host.advance(4);
    CHECK(grid.matter_at({1, 0, 1}).is_empty());
    CHECK(grid.matter_at({3, 0, 1}).is_empty());
    const auto edits = grid.edits_since(cursor);
    REQUIRE(edits);
    const auto crossed = [&](int32 x, voxel value) -> bool {
        return std::ranges::any_of(*edits, [&](const world_edit_batch& batch) {
            return std::ranges::contains(batch.moves, cell_move{{x, 0, 1}, {x, -1, 1}, value, {}});
        });
    };
    CHECK(crossed(1, quick));
    CHECK(crossed(3, grain));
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
        host.advance(2);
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
        REQUIRE(changes->size() == 3);
        CHECK((*changes)[0].tick == 2);
        CHECK((*changes)[1].tick == 3);
        CHECK((*changes)[2].tick == 4);
        CHECK(host.grid().matter_at({1, 4, 1}) == quick);
        CHECK(host.grid().matter_at({0, 5, 1}) == grain);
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
    host.advance(2);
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
    host.advance(3);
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
    "checks limit a page of supported grains independently of the start budget",
    "[world][cells][budget]"
) {
    cell_world host;
    auto& limits = host.sim().settings();
    CHECK(limits.checks_per_tick == 2048);
    CHECK(limits.starts_per_tick == 512);
    limits.pages_per_tick  = 1;
    limits.checks_per_tick = 2;
    limits.starts_per_tick = 1;
    auto edit              = host.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({0, 4, 1}, {7, 4, 1}, support) == 8);
    REQUIRE(edit->fill_voxels({0, 5, 1}, {7, 5, 1}, grain) == 8);
    REQUIRE(edit->commit());
    const auto* held = host.grid().find_chunk({});
    REQUIRE(held);
    host.advance(2);
    REQUIRE(host.sim().stats().checks == 0);
    for (uint64 pass = 1; pass <= 4; ++pass) {
        host.advance(1);
        const auto& stats = host.sim().stats();
        REQUIRE(stats.checks == 2 * pass);
        CHECK(stats.jobs == pass);
        CHECK(stats.starts == 0);
        CHECK(stats.moves == 0);
        if (pass < 4) {
            REQUIRE(held->active_cells(0));
            CHECK(held->active_cells(0)->count() == 8 - 2 * pass);
            CHECK(stats.deferred_pages == 1);
        }
    }
    CHECK(held->activity().none());
    CHECK(host.sim().stats().ready_pages == 0);
    host.advance(9);
    CHECK(host.sim().stats().checks == 8);
    CHECK(host.sim().stats().jobs == 4);
}

TEST_CASE(
    "one page admits a grain per tick while earlier flights keep their period",
    "[world][cells][budget]"
) {
    cell_world host;
    auto& limits           = host.sim().settings();
    limits.pages_per_tick  = 2;
    limits.checks_per_tick = 2;
    limits.starts_per_tick = 1;
    limits.moves_per_tick  = 4;
    for (const int32 z : {1, 3}) {
        for (int32 x = 0; x <= 6; x += 2) {
            host.place({x, 2, z}, support);
            host.place({x, 7, z}, grain);
        }
    }
    for (int32 tick = 1; tick <= 24; ++tick) {
        INFO("tick " << tick);
        const auto cursor = host.grid().edit_serial();
        host.grid().wake_cells({0, 7, 1}, {6, 7, 3});
        REQUIRE(host.grid().edit_serial() == cursor);
        const auto before = host.sim().stats();
        host.advance(1);
        const auto& after = host.sim().stats();
        REQUIRE(after.checks - before.checks <= limits.checks_per_tick);
        REQUIRE(after.starts == static_cast<uint64>(std::clamp(tick - 2, 0, 8)));
        CHECK(after.late_moves == 0);
        if (before.starts == 8) {
            CHECK(after.checks == before.checks);
        }
        uint64 expected = 0;
        for (int32 start = 3; start <= std::min(tick, 10); ++start) {
            expected += static_cast<uint64>(std::min(4, 1 + (tick - start) / 3));
        }
        REQUIRE(after.moves == expected);
    }
    REQUIRE(host.grid().moving_cells().empty());
    REQUIRE(host.grid().find_chunk({})->activity().none());
    for (const int32 z : {1, 3}) {
        for (int32 x = 0; x <= 6; x += 2) {
            CHECK(host.grid().matter_at({x, 3, z}) == grain);
        }
    }
}

TEST_CASE(
    "an overdue start wins over a fresh lower index on the same page", "[world][cells][budget]"
) {
    cell_world host;
    auto& limits           = host.sim().settings();
    limits.checks_per_tick = 2;
    limits.starts_per_tick = 1;
    for (int32 x = 4; x <= 7; ++x) {
        host.place({x, 7, 1}, grain);
    }
    host.advance(3);
    REQUIRE(host.sim().stats().starts == 1);
    host.place({0, 7, 1}, grain);
    host.advance(2);
    auto& grid = host.grid();
    REQUIRE(host.sim().stats().starts == 3);
    REQUIRE(grid.matter_at({7, 7, 1}) == grain);
    REQUIRE(grid.matter_at({0, 7, 1}) == grain);
    host.advance(1);
    CHECK(host.sim().stats().starts == 4);
    CHECK(grid.matter_at({7, 7, 1}).is_empty());
    CHECK(grid.matter_at({7, 6, 1}) == grain);
    CHECK(grid.matter_at({0, 7, 1}) == grain);
    CHECK(grid.matter_at({0, 6, 1}).is_empty());
    host.advance(1);
    CHECK(host.sim().stats().starts == 5);
    CHECK(grid.matter_at({0, 6, 1}) == grain);
}

TEST_CASE(
    "repeated wakes on one page do not starve an older check on another page",
    "[world][cells][budget]"
) {
    cell_world host;
    auto& limits           = host.sim().settings();
    limits.pages_per_tick  = 1;
    limits.checks_per_tick = 1;
    limits.starts_per_tick = 1;
    auto edit              = host.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({0, 4, 1}, {7, 4, 1}, support) == 8);
    REQUIRE(edit->fill_voxels({0, 5, 1}, {7, 5, 1}, grain) == 8);
    REQUIRE(edit->set_voxel({9, 3, 1}, support));
    REQUIRE(edit->set_voxel({9, 5, 1}, grain));
    REQUIRE(edit->commit());
    for (int32 tick = 1; tick <= 18; ++tick) {
        host.grid().wake_cells({0, 5, 1}, {7, 5, 1});
        const auto before = host.sim().stats().checks;
        host.advance(1);
        REQUIRE(host.sim().stats().checks - before <= 1);
    }
    REQUIRE(host.grid().matter_at({9, 4, 1}) == grain);
    CHECK(host.sim().stats().starts == 1);
    CHECK(host.sim().stats().moves == 1);
    host.advance(15);
    REQUIRE(host.grid().find_chunk({})->activity().none());
    CHECK(host.sim().stats().ready_pages == 0);
    const auto idle = host.sim().stats();
    host.advance(9);
    CHECK(host.sim().stats().jobs == idle.jobs);
    CHECK(host.sim().stats().checks == idle.checks);
}

TEST_CASE(
    "flights keep their deadlines across saturated pages and worker counts",
    "[world][cells][budget][motion]"
) {
    cell_world server{1};
    cell_world parallel{4};
    uint32 pages = 4;
    uint32 moves = 2;
    SECTION("only one page fits") {
        pages = 1;
    }
    SECTION("only one move fits") {
        moves = 1;
    }
    SECTION("one page and one move fit together") {
        pages = 1;
        moves = 1;
    }
    for (auto* host : {&server, &parallel}) {
        auto& limits           = host->sim().settings();
        limits.pages_per_tick  = pages;
        limits.moves_per_tick  = moves;
        limits.checks_per_tick = 2;
        limits.starts_per_tick = 1;
        for (int32 x = -12; x <= 12; x += 4) {
            host->place({x, 1, 1}, support);
        }
        host->place({12, 7, 1}, grain, voxel_state{28});
        host->advance(3);
        REQUIRE(host->sim().stats().starts == 1);
        for (int32 i = 0; i < 6; ++i) {
            const int32 x = host == &server ? -12 + 4 * i : 8 - 4 * i;
            host->place({x, 7, 1}, grain, voxel_state{static_cast<uint8>(x + 16)});
        }
    }
    for (uint64 tick = 4; tick <= 96; ++tick) {
        INFO("tick " << tick);
        const auto a = server.grid().edit_serial();
        const auto b = parallel.grid().edit_serial();
        server.grid().wake_cells({-12, 7, 1}, {12, 7, 1});
        REQUIRE(server.grid().edit_serial() == a);
        step_flights(server, 2);
        step_flights(parallel, 2);
        const auto& after = server.sim().stats();
        CHECK(after.checks == parallel.sim().stats().checks);
        CHECK(after.starts == parallel.sim().stats().starts);
        CHECK(after.moves == parallel.sim().stats().moves);
        const auto edits = server.grid().edits_since(a);
        const auto other = parallel.grid().edits_since(b);
        REQUIRE(edits);
        REQUIRE(other);
        REQUIRE(edits->size() == other->size());
        for (std::size_t i = 0; i < edits->size(); ++i) {
            const auto& batch = (*edits)[i];
            REQUIRE(batch.moves == (*other)[i].moves);
            REQUIRE(batch.cells == (*other)[i].cells);
        }
        for (const auto& flight : server.grid().moving_cells()) {
            const auto other_flight = moving_at(parallel.grid(), flight.move.to);
            REQUIRE(other_flight.tick == flight.tick);
            REQUIRE(other_flight.next_tick == flight.next_tick);
        }
        if (!edits->empty()) {
            require_equal(server, parallel);
        }
        if (after.starts == 7 && after.ready_pages == 0) {
            break;
        }
    }
    REQUIRE(server.sim().stats().starts == 7);
    REQUIRE(server.sim().stats().moves == 35);
    REQUIRE(server.sim().stats().ready_pages == 0);
    CHECK(server.grid().moving_cells().empty());
    CHECK(parallel.grid().moving_cells().empty());
    for (int32 x = -12; x <= 12; x += 4) {
        CHECK(server.grid().matter_at({x, 2, 1}) == grain);
        CHECK(server.grid().get_state({x, 2, 1}) == voxel_state{static_cast<uint8>(x + 16)});
    }
}

TEST_CASE(
    "grains starting together keep their scheduled turns while crossing a page seam",
    "[world][cells][budget][motion]"
) {
    cell_world host;
    auto& limits           = host.sim().settings();
    limits.pages_per_tick  = 1;
    limits.moves_per_tick  = 2;
    limits.checks_per_tick = 2;
    limits.starts_per_tick = 2;
    auto& grid             = host.grid();
    auto edit              = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({2, 1, 1}, support));
    REQUIRE(edit->set_voxel({5, 1, 1}, support));
    REQUIRE(edit->set_voxel({2, 12, 1}, grain));
    REQUIRE(edit->set_voxel({5, 13, 1}, grain));
    REQUIRE(edit->commit());
    std::array<uint64, 2> crossings{};
    bool slowed = false;
    for (uint64 tick = 1; tick <= 48; ++tick) {
        INFO("tick " << tick);
        const auto cursor = grid.edit_serial();
        step_flights(host, 2);
        if (tick == 3) {
            CHECK(host.sim().stats().checks == 2);
            REQUIRE(host.sim().stats().starts == 2);
        }
        for (const auto& flight : grid.moving_cells()) {
            slowed |= flight.next_tick > flight.tick + 3;
        }
        const auto edits = grid.edits_since(cursor);
        REQUIRE(edits);
        for (const auto& batch : *edits) {
            for (const auto& move : batch.moves) {
                if (move.from.y == 8 && move.to.y == 7) {
                    const auto lane = move.from.x == 2 ? 0U : 1U;
                    crossings[lane] = tick;
                }
            }
        }
    }
    CHECK(slowed);
    CHECK(crossings[0] != 0);
    CHECK(crossings[1] != 0);
    CHECK(host.sim().stats().starts == 2);
    CHECK(host.sim().stats().moves == 21);
    CHECK(grid.matter_at({2, 2, 1}) == grain);
    CHECK(grid.matter_at({5, 2, 1}) == grain);
    CHECK(grid.moving_cells().empty());
    CHECK(grid.find_chunk({})->activity().none());
}

TEST_CASE(
    "a following grain cannot reach the next cell before the grain below clears it",
    "[world][cells][budget][motion]"
) {
    cell_world host;
    auto& grid                           = host.grid();
    host.sim().settings().moves_per_tick = 2;
    for (int32 x = 0; x <= 8; ++x) {
        host.place({x, 6, 1}, grain);
    }
    host.place({0, 7, 2}, grain);
    host.place({0, 8, 2}, grain);
    bool following = false;
    for (int32 i = 0; i < 24; ++i) {
        host.advance(1);
        const auto cells = grid.moving_cells();
        for (const auto& upper : cells) {
            if (upper.move.to.z != 2) {
                continue;
            }
            const auto below = upper.move.to - vec3i{0, 1, 0};
            const auto lower = std::ranges::find(cells, below, [](const moving_cell& item) {
                return item.move.to;
            });
            if (lower != cells.end()) {
                following = true;
                CHECK(upper.next_tick >= lower->next_tick);
            }
        }
    }
    CHECK(following);
    CHECK(host.sim().stats().late_moves == 0);
}

TEST_CASE(
    "an overloaded layer keeps starting grains and moving earlier flights until all are airborne",
    "[world][cells][budget][motion]"
) {
    cell_world host;
    auto& limits           = host.sim().settings();
    limits.pages_per_tick  = 12;
    limits.moves_per_tick  = 20;
    limits.checks_per_tick = 20;
    limits.starts_per_tick = 5;
    constexpr int32 side   = 10;
    constexpr int32 start  = 31;
    constexpr int32 rest   = 3;
    constexpr uint32 count = side * side;
    auto& grid             = host.grid();
    auto edit              = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({0, rest - 1, 0}, {side - 1, rest - 1, side - 1}, support) == count);
    REQUIRE(edit->fill_voxels({0, start, 0}, {side - 1, start, side - 1}, grain) == count);
    REQUIRE(edit->commit());
    const auto* held = grid.find_chunk({});
    REQUIRE(held);
    std::bitset<count> launched;
    std::unordered_set<uint64> identities;
    bool continued = false;
    bool slowed    = false;
    bool full      = false;
    for (uint64 tick = 1; tick <= 256; ++tick) {
        INFO("tick " << tick);
        const auto before = host.sim().stats();
        step_flights(host, rest);
        const auto& after = host.sim().stats();
        const auto moving = grid.moving_cells();
        if (tick >= 3 && before.starts < count) {
            const auto admitted = after.starts - before.starts;
            REQUIRE(admitted > 0);
            REQUIRE(moving.size() == after.starts);
            continued |= after.moves - before.moves > admitted;
            REQUIRE(std::ranges::all_of(moving, [](const moving_cell& item) {
                return item.move.to.y > rest;
            }));
        }
        full |= moving.size() == count;
        for (const auto& flight : moving) {
            slowed |= flight.next_tick > flight.tick + 3;
            if (flight.tick != tick || flight.move.from != flight.origin) {
                continue;
            }
            REQUIRE(flight.origin.y == start);
            const auto slot = static_cast<std::size_t>(flight.origin.x + side * flight.origin.z);
            REQUIRE(slot < count);
            REQUIRE_FALSE(launched[slot]);
            launched.set(slot);
            REQUIRE(flight.id != 0);
            REQUIRE(identities.insert(flight.id).second);
        }
        REQUIRE(launched.count() == after.starts);
        const auto voxels = held->get_volume()->read_voxels();
        for (int32 z = 0; z < side; ++z) {
            for (int32 x = 0; x < side; ++x) {
                int32 grains = 0;
                for (int32 y = rest; y <= start; ++y) {
                    grains += voxels.voxel_at({x, y, z}) == grain ? 1 : 0;
                }
                REQUIRE(grains == 1);
            }
        }
        if (full && moving.empty() && after.ready_pages == 0) {
            break;
        }
    }
    CHECK(continued);
    CHECK(slowed);
    CHECK(full);
    CHECK(launched.all());
    CHECK(host.sim().stats().moves == count * (start - rest));
    CHECK(host.sim().stats().ready_pages == 0);
    CHECK(grid.moving_cells().empty());
    CHECK(held->activity().none());
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            CHECK(grid.matter_at({x, rest, z}) == grain);
        }
    }
}

TEST_CASE(
    "cancelling or unloading a flight releases its scheduled turn for another page",
    "[world][cells][budget][motion]"
) {
    cell_world host;
    auto& limits          = host.sim().settings();
    limits.pages_per_tick = 1;
    limits.moves_per_tick = 1;
    auto& grid            = host.grid();
    host.place({-1, 7, 1}, grain);
    host.place({1, 4, 1}, support);
    host.advance(3);
    const auto first = moving_at(grid, {-1, 6, 1});
    REQUIRE(first.next_tick == 6);
    SECTION("cancel") {
        grid.clear_cell(first.move.to);
    }
    SECTION("unload") {
        const auto retired = grid.unload_chunk({-1, 0, 0});
        REQUIRE(retired);
    }
    REQUIRE(grid.moving_cells().empty());
    host.place({1, 7, 1}, grain);
    host.advance(3);
    const auto second = moving_at(grid, {1, 6, 1});
    CHECK(second.id != first.id);
    CHECK(second.tick == first.next_tick);
    CHECK(second.next_tick == second.tick + 3);
    host.advance(6);
    CHECK(grid.matter_at({1, 5, 1}) == grain);
    CHECK(grid.moving_cells().empty());
    CHECK(host.sim().stats().late_moves == 0);
    CHECK(host.sim().stats().starts == 2);
    CHECK(host.sim().stats().moves == 3);
    CHECK(host.sim().stats().ready_pages == 0);
}

TEST_CASE(
    "a large wave checks more cells than it admits in the same order across worker counts",
    "[world][cells][budget]"
) {
    for (const uint32 layers : {1U, 4U}) {
        INFO("layers " << layers);
        cell_world server{1};
        cell_world parallel{4};
        for (auto* host : {&server, &parallel}) {
            auto& limits           = host->sim().settings();
            limits.pages_per_tick  = 80 * layers;
            limits.checks_per_tick = 4352 * layers;
            limits.starts_per_tick = 1024 * layers;
            limits.moves_per_tick  = 2048 * layers;
            auto edit              = host->grid().begin_edit();
            REQUIRE(edit);
            for (uint32 layer = 0; layer < layers; ++layer) {
                const int32 y = 7 + static_cast<int32>(layer) * 8;
                REQUIRE(edit->fill_voxels({-48, y - 2, 0}, {47, y - 2, 47}, support) == 4608);
                for (int32 half = 0; half < 2; ++half) {
                    const int32 x = (host == &server ? half : 1 - half) * 48 - 48;
                    REQUIRE(edit->fill_voxels({x, y, 0}, {x + 47, y, 47}, grain) == 2304);
                }
            }
            REQUIRE(edit->commit());
        }
        for (int32 tick = 1; tick <= 15; ++tick) {
            INFO("tick " << tick);
            const auto a      = server.grid().edit_serial();
            const auto b      = parallel.grid().edit_serial();
            const auto before = server.sim().stats();
            server.advance(1);
            parallel.advance(1);
            const auto& after = server.sim().stats();
            CHECK(after.checks - before.checks <= 4352 * layers);
            CHECK(after.starts - before.starts <= 1024 * layers);
            if (tick == 3) {
                REQUIRE(after.checks == 4352 * layers);
                REQUIRE(after.starts == 1024 * layers);
                CHECK(after.jobs == 68 * layers);
            }
            const auto edits = server.grid().edits_since(a);
            const auto other = parallel.grid().edits_since(b);
            REQUIRE(edits);
            REQUIRE(other);
            REQUIRE(edits->size() == other->size());
            for (std::size_t i = 0; i < edits->size(); ++i) {
                REQUIRE((*edits)[i].moves == (*other)[i].moves);
                REQUIRE((*edits)[i].cells == (*other)[i].cells);
            }
        }
        for (auto* host : {&server, &parallel}) {
            CHECK(host->sim().stats().starts == 4608 * layers);
            CHECK(host->sim().stats().moves == 4608 * layers);
            CHECK(host->sim().stats().ready_pages == 0);
            CHECK(host->grid().moving_cells().empty());
        }
    }
}

TEST_CASE(
    "a refused step preserves flights and pending starts until the retry commits",
    "[world][cells][budget][motion]"
) {
    cell_world host;
    auto& limits           = host.sim().settings();
    limits.checks_per_tick = 2;
    limits.starts_per_tick = 1;
    auto& grid             = host.grid();
    for (const int32 x : {1, 3, 5, 9}) {
        host.place({x, 2, 1}, support);
    }
    host.place({1, 7, 1}, grain);
    host.advance(3);
    const auto first = moving_at(grid, {1, 6, 1});
    for (const int32 x : {3, 5, 9}) {
        host.place({x, 7, 1}, grain);
    }
    host.advance(2);
    const auto* held = grid.find_chunk({});
    REQUIRE(held);
    REQUIRE(held->active_cells(0));
    REQUIRE(held->active_cells(1));
    const auto left  = *held->active_cells(0);
    const auto right = *held->active_cells(1);
    REQUIRE(left.count() == 3);
    REQUIRE(right.count() == 1);
    const auto cursor = grid.edit_serial();
    {
        auto busy = grid.begin_edit();
        REQUIRE(busy);
        host.advance(1);
        REQUIRE(grid.edit_serial() == cursor);
        REQUIRE(host.sim().stats().retries == 1);
        CHECK(host.sim().stats().starts == 1);
        CHECK(host.sim().stats().moves == 1);
        CHECK(host.sim().stats().late_moves == 0);
        CHECK(moving_at(grid, {1, 6, 1}).id == first.id);
        REQUIRE(held->active_cells(0));
        REQUIRE(held->active_cells(1));
        CHECK(*held->active_cells(0) == left);
        CHECK(*held->active_cells(1) == right);
    }
    host.advance(1);
    CHECK(moving_at(grid, {1, 5, 1}).id == first.id);
    CHECK(host.sim().stats().late_moves == 1);
    CHECK(host.sim().stats().starts == 2);
    host.advance(24);
    CHECK(host.sim().stats().late_moves == 1);
    CHECK(host.sim().stats().starts == 4);
    CHECK(host.sim().stats().moves == 16);
    CHECK(host.sim().stats().ready_pages == 0);
    CHECK(grid.moving_cells().empty());
    CHECK(held->activity().none());
    for (const int32 x : {1, 3, 5, 9}) {
        CHECK(grid.matter_at({x, 3, 1}) == grain);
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
    host.advance(2);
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
        server.advance(3);
        parallel.advance(3);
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
    for (const auto& batch : *changes) {
        for (const auto& delta : batch.cells) {
            const auto p = delta.cell;
            latest.insert_or_assign({p.x, p.y, p.z}, delta);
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
    for (const auto& batch : *changes) {
        for (const auto& part : batch.chunks) {
            if (!part.activity) {
                continue;
            }
            auto* held = guest.grid().get_chunk(part.coord);
            REQUIRE(held);
            REQUIRE_FALSE(part.active_cells.empty());
            for (const auto& page : part.active_cells) {
                static_cast<void>(held->set_active_cells(page.page, page.cells));
            }
            CHECK(held->activity() == part.active_pages);
        }
    }
    guest.advance(3);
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
