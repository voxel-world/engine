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
