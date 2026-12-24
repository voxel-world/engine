#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.testing;
import vw.testing.scratch;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;

namespace {

constexpr int32 units = default_world_units_per_voxel;
constexpr residency_shells tall_view{
    .near      = {.radius = 1, .half_height = 1},
    .visible   = {.radius = 1, .half_height = 50},
    .far_tiles = 1
};
constexpr voxel tower{color_ids::red[5], material_id{2}};

auto shallow() -> std::unique_ptr<terrain_generator> {
    perlin_terrain_generator::params params{};
    params.world_bottom_y = -128;
    params.island         = false;
    return std::make_unique<perlin_terrain_generator>(params);
}

class stored_world {
public:
    stored_world(
        std::shared_ptr<content::world_store> store,
        std::unique_ptr<terrain_generator> generator,
        task_executor& jobs
    ) {
        auto& gs = world_.system<world_grid_system>();
        gs.set_grid(std::make_unique<world_grid>(world_, units));
        gs.set_generator(
            std::make_unique<tile_generator>(store, std::move(generator), jobs, units)
        );
        auto saver = std::make_unique<chunk_saver>(store, jobs);
        saver->set_quiet_seconds(0.5F);
        gs.set_saver(std::move(saver));
        viewer_ =
            world_.create().with<transform_component>().with<world_view_component>().get_entity();
        world_.edit<world_view_component>(viewer_).shells = tall_view;
        settle();
    }

    ~stored_world() {
        world_.system<world_grid_system>().shutdown();
    }

    stored_world(const stored_world&)                    = delete;
    auto operator=(const stored_world&) -> stored_world& = delete;

    auto settle() -> void {
        auto& gs            = world_.system<world_grid_system>();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{120};
        int32 calm          = 0;
        while (calm < 12 && std::chrono::steady_clock::now() < deadline) {
            world_.update(0.016F);
            const bool waiting = !gs.streaming_settled() || !gs.light_settled();
            calm               = waiting ? 0 : calm + 1;
            if (waiting && gs.status().tiles_pending > 0) {
                gs.generator()->wait_idle();
            }
        }
        const auto& status = gs.status();
        const auto& stats  = gs.get_stats();
        INFO(
            "streaming "
            << gs.streaming_settled() << " light " << gs.light_settled() << " visible "
            << status.visible_missing << "/" << status.visible_total << " tiles "
            << status.tiles_pending << " ready " << stats.ready_count << " staged "
            << stats.staged_count << " reads " << stats.reads_pending << " backlog "
            << stats.light_backlog << " waiting " << stats.light_waiting
        );
        REQUIRE(calm >= 12);
    }

    auto pass_time(
        float32 seconds
    ) -> void {
        for (int32 frame = 0; frame < 64; ++frame) {
            world_.update(0.016F);
        }
        world_.update(seconds);
        for (int32 frame = 0; frame < 8; ++frame) {
            world_.update(0.016F);
        }
        world_.system<world_grid_system>().saver()->wait();
    }

    auto move_to_column(
        vec2i column
    ) -> void {
        const auto span = static_cast<float32>(chunk::size * units);
        world_.edit<transform_component>(viewer_).set_position(
            vec3f{
                (static_cast<float32>(column.x) + 0.5F) * span,
                0.0F,
                (static_cast<float32>(column.y) + 0.5F) * span
            }
        );
        world_.registry().request_change<world_view_component>(viewer_);
        settle();
    }

    [[nodiscard]] auto grid() -> world_grid& {
        return *world_.system<world_grid_system>().grid();
    }

    [[nodiscard]] auto saver() -> chunk_saver& {
        return *world_.system<world_grid_system>().saver();
    }

private:
    world world_;
    entity viewer_;
};

auto make_store(
    const std::filesystem::path& root
) -> std::shared_ptr<content::world_store> {
    auto store = content::world_store::create_on_disk(
        root, {.generator = "perlin"}, content::catalog_versions::engine_defaults()
    );
    REQUIRE(store);
    return *store;
}

auto reopen_store(
    const std::filesystem::path& root
) -> std::shared_ptr<content::world_store> {
    auto store =
        content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
    REQUIRE(store);
    return *store;
}

auto voxel_at(
    const world_grid& grid, vec3i cell
) -> voxel {
    return grid.get_voxel(cell * grid.world_units_per_voxel());
}

struct dig_site {
    vec3i low{};
    vec3i high{};
};

auto require_edits(
    world_grid& grid, const dig_site& pit, std::string_view stage
) -> void {
    INFO(stage);
    REQUIRE(grid.has_column({0, 0}));
    for (int32 y = pit.low.y; y <= pit.high.y; ++y) {
        REQUIRE(voxel_at(grid, {pit.low.x + 2, y, pit.low.z + 2}).is_empty());
    }
    REQUIRE(voxel_at(grid, {20, 3000, 20}) == tower);
    REQUIRE(voxel_at(grid, {20, 3003, 20}) == tower);
    const auto* top = grid.find_chunk({0, 3000 / chunk::size, 0});
    REQUIRE(top != nullptr);
    if (stage != "edited") {
        REQUIRE(top->get_volume()->is_lit());
    }
}

}  // namespace

TEST_CASE(
    "an edit survives unloading its column and restarting without the generator",
    "[storage][persistence]"
) {
    const testing::scratch_directory scratch{"world-persistence"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    dig_site pit{};
    {
        stored_world session{make_store(root), shallow(), jobs};
        auto& grid         = session.grid();
        const auto surface = grid.get_surface_voxel_y(12, 12);
        REQUIRE(surface);
        pit = {.low = {10, *surface - 6, 10}, .high = {16, *surface, 16}};
        REQUIRE(grid.carve(pit.low, pit.high) > 0);

        auto edit = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->fill_voxels({20, 3000, 20}, {21, 3003, 21}, tower));
        REQUIRE(edit->commit());
        require_edits(grid, pit, "edited");

        session.pass_time(1.0F);
        REQUIRE(session.saver().stats().chunks_saved > 0);
        REQUIRE(session.saver().stats().failures == 0);

        session.move_to_column({60, 60});
        REQUIRE_FALSE(session.grid().has_column({0, 0}));
        session.move_to_column({0, 0});
        require_edits(session.grid(), pit, "returned");
    }

    stored_world offline{reopen_store(root), nullptr, jobs};
    require_edits(offline.grid(), pit, "offline");
}

TEST_CASE(
    "an edit made just before unloading is written by the forced save", "[storage][persistence]"
) {
    const testing::scratch_directory scratch{"world-persistence-forced"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    {
        stored_world session{make_store(root), shallow(), jobs};
        auto edit = session.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->fill_voxels({20, 3000, 20}, {21, 3003, 21}, tower));
        REQUIRE(edit->commit());
        session.move_to_column({30, 30});
        session.saver().wait();
        REQUIRE(session.saver().stats().chunks_saved > 0);
    }
    stored_world offline{reopen_store(root), nullptr, jobs};
    REQUIRE(voxel_at(offline.grid(), {20, 3001, 20}) == tower);
}

TEST_CASE(
    "edits beyond the world height are refused", "[storage][persistence]"
) {
    task_executor jobs;
    stored_world session{
        content::world_store::in_memory({}, content::catalog_versions::engine_defaults()),
        shallow(),
        jobs
    };
    const int32 above = (content::world_chunk_max_y + 1) * chunk::size;
    auto edit         = session.grid().begin_edit();
    REQUIRE(edit);
    const auto refused = edit->set_voxel({5, above + 3, 5}, tower);
    REQUIRE_FALSE(refused);
    REQUIRE(refused.error() == world_edit_error::outside_world);
}

TEST_CASE(
    "saving edits costs the frame little on the controlling thread", "[.][measure][storage]"
) {
    task_executor jobs;
    stored_world session{
        content::world_store::in_memory({}, content::catalog_versions::engine_defaults()),
        shallow(),
        jobs
    };
    auto& grid       = session.grid();
    const auto floor = grid.get_surface_voxel_y(0, 0);
    REQUIRE(floor);
    float32 worst_round = 0.0F;
    for (int32 round = 0; round < 8; ++round) {
        auto edit = grid.begin_edit();
        REQUIRE(edit);
        const voxel fill = (round % 2) == 0 ? voxel{} : tower;
        REQUIRE(edit->fill_voxels({-60, *floor - 6, -60}, {60, *floor, 60}, fill));
        REQUIRE(edit->commit());
        session.pass_time(1.0F);
        if ((round % 4) == 3) {
            session.move_to_column({30, 30});
            session.move_to_column({0, 0});
        }
        worst_round = std::max(worst_round, session.saver().stats().max_frame_ms);
    }
    const auto saved = session.saver().stats();
    std::println(
        "saver: {} chunks saved, {} tiles written, longest frame share {:.3f} ms, longest worker "
        "write {:.2f} ms",
        saved.chunks_saved,
        saved.tiles_written,
        saved.max_frame_ms,
        saved.max_write_ms
    );
    REQUIRE(saved.chunks_saved > 0);
    REQUIRE(saved.failures == 0);
}

TEST_CASE(
    "a freshly loaded world without edits saves nothing", "[storage]"
) {
    task_executor jobs;
    stored_world session{
        content::world_store::in_memory({}, content::catalog_versions::engine_defaults()),
        shallow(),
        jobs
    };
    session.pass_time(3.0F);
    session.pass_time(3.0F);
    const auto saved = session.saver().stats();
    REQUIRE(saved.chunks_saved == 0);
    REQUIRE(saved.dirty == 0);
}

namespace {

auto sky_at(
    const world_grid& grid, vec3i cell
) -> std::optional<uint8> {
    const auto floor_div = [](int32 value) {
        return value >= 0 ? value / chunk::size : ((value + 1) / chunk::size) - 1;
    };
    const vec3i coord{floor_div(cell.x), floor_div(cell.y), floor_div(cell.z)};
    const auto* held = grid.find_chunk(coord);
    if (held == nullptr || held->get_volume() == nullptr ||
        held->get_volume()->light() == nullptr) {
        return std::nullopt;
    }
    const vec3i local = cell - (coord * chunk::size);
    return held->get_volume()->light()->level_at(local.x, local.y, local.z);
}

}  // namespace

TEST_CASE(
    "leaving right after an edit does not store the sky from before it", "[storage][persistence]"
) {
    const testing::scratch_directory scratch{"world-stale-sky"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    dig_site pit{};
    {
        stored_world session{make_store(root), shallow(), jobs};
        auto& grid         = session.grid();
        const auto surface = grid.get_surface_voxel_y(12, 12);
        REQUIRE(surface);
        pit = {.low = {10, *surface - 6, 10}, .high = {16, *surface, 16}};
        REQUIRE(grid.carve(pit.low, pit.high) > 0);
    }
    const vec3i floor{13, pit.low.y, 13};

    stored_world reference{
        content::world_store::in_memory({}, content::catalog_versions::engine_defaults()),
        shallow(),
        jobs
    };
    REQUIRE(reference.grid().carve(pit.low, pit.high) > 0);
    reference.settle();
    const auto expected = sky_at(reference.grid(), floor);
    REQUIRE(expected);

    stored_world offline{reopen_store(root), nullptr, jobs};
    REQUIRE(voxel_at(offline.grid(), floor).is_empty());
    REQUIRE(sky_at(offline.grid(), floor) == expected);
}

TEST_CASE(
    "a quiet save during a relight stores the edit at once and the sky once it settles",
    "[storage][persistence]"
) {
    auto store = content::world_store::in_memory({}, content::catalog_versions::engine_defaults());
    task_executor jobs;
    stored_world session{store, shallow(), jobs};
    bool pending = true;
    session.saver().set_light_pending([&pending](vec3i) { return pending; });
    auto& grid         = session.grid();
    const auto surface = grid.get_surface_voxel_y(12, 12);
    REQUIRE(surface);
    const dig_site pit{.low = {10, *surface - 6, 10}, .high = {16, *surface, 16}};
    REQUIRE(grid.carve(pit.low, pit.high) > 0);
    const vec3i floor{13, pit.low.y, 13};
    const vec3i chunk{0, floor.y >> 6, 0};

    const auto stored = [&]() -> std::optional<content::decoded_chunk> {
        const auto column = store->load_column({chunk.x, chunk.z});
        REQUIRE(column);
        REQUIRE(*column);
        const auto held = (*column)->find(chunk.y);
        REQUIRE(held);
        auto decoded = content::decode_chunk(*held, units);
        REQUIRE(decoded);
        return std::move(*decoded);
    };

    session.pass_time(1.0F);
    const auto during = stored();
    const vec3i local = floor - chunk * chunk::size;
    REQUIRE(during->voxels.read().voxel_at(local).is_empty());
    REQUIRE_FALSE(during->sky.has_value());
    const auto saves_during = session.saver().stats().chunks_saved;
    session.pass_time(1.0F);
    REQUIRE(session.saver().stats().chunks_saved == saves_during);

    pending = false;
    session.pass_time(1.0F);
    const auto settled = stored();
    REQUIRE(settled->voxels.read().voxel_at(local).is_empty());
    REQUIRE(settled->sky.has_value());
    const auto saves_settled = session.saver().stats().chunks_saved;
    REQUIRE(saves_settled > saves_during);
    session.pass_time(1.0F);
    REQUIRE(session.saver().stats().chunks_saved == saves_settled);
}

TEST_CASE(
    "a chunk of a tile with a queued save is read only after the save is written",
    "[storage][tiles]"
) {
    auto store = content::world_store::in_memory({}, content::catalog_versions::engine_defaults());
    task_executor jobs;
    tile_generator tiles{store, shallow(), jobs};
    const content::tile_coord tile{0, 0};
    REQUIRE(tiles.request(tile));
    tiles.wait_idle();
    const auto arrival = tiles.try_pop();
    REQUIRE(arrival);
    REQUIRE(arrival->known);

    vec3i stored{};
    bool found = false;
    for (int32 y = content::world_chunk_min_y; y <= content::world_chunk_max_y && !found; ++y) {
        found  = !arrival->directory.column(1, 1).air().has(y);
        stored = {1, y, 1};
    }
    REQUIRE(found);

    column_reader reader{store, jobs, units};
    store->hold_writes(tile);
    content::level_set level;
    level.set(stored.y);
    REQUIRE(reader.request({stored.x, stored.z}, level) == 1);
    reader.wait_idle();
    REQUIRE_FALSE(reader.try_pop());
    REQUIRE(reader.stats().deferred == 1);
    store->release_writes(tile);
    reader.wait_idle();
    const auto read = reader.try_pop();
    REQUIRE(read);
    REQUIRE(read->coord == stored);
    REQUIRE_FALSE(read->failed);
    REQUIRE(read->chunk.has_value());
}
