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

auto shallow() -> std::unique_ptr<tile_builder> {
    return testing::prepared_builder(testing::prepared_terrain::shallow);
}

class stored_world {
public:
    stored_world(
        std::shared_ptr<content::world_store> store,
        std::unique_ptr<tile_builder> generator,
        task_executor& jobs
    ) {
        auto& gs = world_.system<world_grid_system>();
        gs.set_grid(std::make_unique<world_grid>(world_, units));
        gs.set_generator(
            std::make_unique<generation_queue>(store, std::move(generator), jobs, units)
        );
        auto saver = std::make_unique<checkpoint_writer>(store, jobs);
        saver->set_interval(0.5F);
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

    auto tick(
        float32 seconds
    ) -> void {
        world_.update(seconds);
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

    auto look_away() -> void {
        world_.registry().remove<world_view_component>(viewer_);
        settle();
    }

    auto move_to_column(
        vec2i column
    ) -> void {
        if (!world_.registry().has<world_view_component>(viewer_)) {
            world_.registry().add(viewer_, world_view_component{.shells = tall_view});
        }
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

    [[nodiscard]] auto leave_column(
        vec2i column
    ) -> bool {
        look_away();
        return testing::wait_until(
            [&] { return !grid().has_column(column); }, [&] { world_.update(0.016F); }
        );
    }

    [[nodiscard]] auto status() -> const residency_status& {
        return world_.system<world_grid_system>().status();
    }

    [[nodiscard]] auto saver() -> checkpoint_writer& {
        return *world_.system<world_grid_system>().saver();
    }

private:
    world world_;
    entity viewer_;
};

auto make_store(
    const std::filesystem::path& root, std::span<const content::tile_coord> fresh_tiles = {}
) -> std::shared_ptr<content::world_store> {
    auto store =
        testing::open_prepared_world(testing::prepared_terrain::shallow, root, fresh_tiles);
    INFO((store ? std::string{} : store.error()));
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

        REQUIRE(session.leave_column({0, 0}));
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
        session.look_away();
        session.saver().wait();
        REQUIRE(session.saver().stats().chunks_saved > 0);
    }
    stored_world offline{reopen_store(root), nullptr, jobs};
    REQUIRE(voxel_at(offline.grid(), {20, 3001, 20}) == tower);
}

TEST_CASE(
    "edits beyond the world height are refused", "[storage][persistence]"
) {
    const testing::scratch_directory scratch{"world-prepared"};
    task_executor jobs;
    stored_world session{
        make_store(scratch.path() / "world"),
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
    const testing::scratch_directory scratch{"world-prepared"};
    task_executor jobs;
    stored_world session{
        make_store(scratch.path() / "world"),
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
            session.look_away();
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
    const testing::scratch_directory scratch{"world-prepared"};
    task_executor jobs;
    constexpr std::array generated{content::tile_coord{0, 0}};
    stored_world session{
        make_store(scratch.path() / "world", generated),
        shallow(),
        jobs
    };
    session.pass_time(3.0F);
    session.pass_time(3.0F);
    const auto saved = session.saver().stats();
    REQUIRE(saved.chunks_saved == 0);
    REQUIRE(saved.checkpoints >= 2);
    REQUIRE(saved.captured == 0);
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
        make_store(scratch.path() / "reference"),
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
    "a chunk of a tile with a queued save is read only after the save is written",
    "[storage][tiles]"
) {
    const testing::scratch_directory scratch{"world-prepared"};
    auto store = make_store(scratch.path() / "world");
    task_executor jobs;
    generation_queue tiles{store, shallow(), jobs};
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
    REQUIRE(reader.request({.column = {stored.x, stored.z}, .levels = level}) == 1);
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

namespace {

auto checkpoint_now(
    stored_world& session
) -> void {
    const uint64 before = session.saver().stats().checkpoints;
    for (int32 frame = 0; frame < 4000; ++frame) {
        session.tick(0.016F);
        const auto now = session.saver().stats().checkpoints;
        if (now >= before + 2 && !session.saver().in_checkpoint()) {
            break;
        }
    }
    session.saver().wait();
    REQUIRE(session.saver().stats().checkpoints >= before + 2);
}

struct tile_room {
    uint64 bytes = 0;
    uint64 live  = 0;
};

auto room_of(
    const std::filesystem::path& file
) -> tile_room {
    std::ifstream in{file, std::ios::binary};
    std::vector<uint8> bytes(std::filesystem::file_size(file));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    const uint64 size = bytes.size();
    const auto opened = content::tile_file::open(
        std::make_unique<content::memory_tile_device>(std::move(bytes)), {0, 0}
    );
    REQUIRE(opened);
    const auto& pages = opened->pages();
    return {
        .bytes = size, .live = uint64{pages.end() - pages.free_pages()} * content::tile_page_size
    };
}

struct blast {
    vec3i low{};
    std::vector<vec3i> cells;
};

auto ten_chunk_blasts() -> std::vector<blast> {
    std::vector<blast> blasts;
    for (int32 at = 0; at < 10; ++at) {
        const vec3i chunk_low = vec3i{at % 2, 40 + (at / 2), 0} * chunk::size;
        blast here{.low = chunk_low, .cells = {}};
        for (int32 cell = 0; cell < 100; ++cell) {
            here.cells.push_back(chunk_low + vec3i{cell % 10, 5 + (cell % 7), cell / 10});
        }
        blasts.push_back(std::move(here));
    }
    return blasts;
}

auto shoot(
    world_grid& grid, std::span<const blast> blasts, voxel value
) -> void {
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    for (const auto& here : blasts) {
        for (const vec3i cell : here.cells) {
            REQUIRE(edit->set_voxel(cell, value));
        }
    }
    REQUIRE(edit->commit());
}

}  // namespace

TEST_CASE(
    "ACTV encodes 512 pages in little endian bit order and rejects malformed masks",
    "[storage][activity]"
) {
    chunk_metadata metadata;
    REQUIRE(metadata.empty());
    CHECK(metadata.sections().empty());
    metadata.activity.set(0);
    metadata.activity.set(7);
    metadata.activity.set(8);
    metadata.activity.set(64);
    metadata.activity.set(3 + 8 * 2 + 64 * 5);
    metadata.activity.set(511);
    content::raw_chunk_section expected{
        .tag = content::section_tag("ACTV"), .bytes = std::vector<uint8>(64, 0)
    };
    expected.bytes[0]  = 0x81;
    expected.bytes[1]  = 0x01;
    expected.bytes[8]  = 0x01;
    expected.bytes[42] = 0x08;
    expected.bytes[63] = 0x80;
    CHECK(metadata.sections() == std::vector{expected});
    const auto decoded = chunk_metadata::from_sections({expected});
    REQUIRE(decoded);
    CHECK(decoded->activity == metadata.activity);
    CHECK_FALSE(chunk_metadata::from_sections({expected, expected}));
    expected.bytes.resize(63);
    CHECK_FALSE(chunk_metadata::from_sections({expected}));
    expected.bytes.resize(65);
    CHECK_FALSE(chunk_metadata::from_sections({expected}));
}

TEST_CASE(
    "ACEL stores only active pages and a pending snapshot retains its own cell masks",
    "[storage][activity]"
) {
    content::raw_chunk_section opaque{.tag = content::section_tag("FUTR"), .bytes = {9, 8, 7}};
    auto metadata = chunk_metadata::from_sections({opaque});
    REQUIRE(metadata);
    cell_activity legacy;
    legacy.set(73);
    metadata->set_activity(legacy);
    cell_activity first;
    first.set(0);
    first.set(15);
    cell_activity last;
    last.set(511);
    CHECK_FALSE(metadata->set_active_cells(512, first));
    REQUIRE(metadata->set_active_cells(511, last));
    REQUIRE(metadata->set_active_cells(6, first));
    CHECK_FALSE(metadata->set_active_cells(6, first));
    const auto captured = *metadata;
    REQUIRE(metadata->set_active_cells(6, last));
    REQUIRE(metadata->set_active_cells(511, {}));
    CHECK(metadata->activity.count() == 2);
    CHECK(metadata->active_cells(511) == nullptr);
    REQUIRE(metadata->active_cells(6));
    CHECK(*metadata->active_cells(6) == last);
    const auto sections = captured.sections();
    REQUIRE(sections.size() == 3);
    CHECK(sections[0] == opaque);
    CHECK(sections[1].tag == content::section_tag("ACTV"));
    CHECK(sections[1].bytes.size() == 64);
    CHECK(sections[2].tag == content::section_tag("ACEL"));
    std::vector<uint8> expected(3 * 64, 0);
    expected[0]     = 1;
    expected[1]     = 0x80;
    expected.back() = 0x80;
    CHECK(sections[2].bytes == expected);
    auto restored = chunk_metadata::from_sections({sections[2], opaque, sections[1]});
    REQUIRE(restored);
    REQUIRE(restored->active_cells(6));
    REQUIRE(restored->active_cells(511));
    CHECK(*restored->active_cells(6) == first);
    CHECK(*restored->active_cells(511) == last);
    CHECK(restored->activity[73]);
    CHECK(restored->active_cells(73) == nullptr);
    CHECK(restored->sections() == sections);
    restored->set_activity(legacy);
    CHECK(restored->sections().size() == 2);
    restored->set_activity({});
    CHECK(restored->sections() == std::vector{opaque});
    CHECK_FALSE(chunk_metadata::from_sections({sections[2]}));
    CHECK_FALSE(chunk_metadata::from_sections({sections[1], sections[2], sections[2]}));
    auto damaged = sections[2];
    damaged.bytes.pop_back();
    CHECK_FALSE(chunk_metadata::from_sections({sections[1], damaged}));
}

TEST_CASE(
    "a change to activity alone survives unloading, restart and a later sleep checkpoint",
    "[storage][checkpoint][persistence][activity]"
) {
    const testing::scratch_directory scratch{"world-activity"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    constexpr vec3i coord{0, 40, 0};
    constexpr vec2i column{coord.x, coord.z};
    const std::vector<content::raw_chunk_section> opaque{
        {.tag = content::section_tag("FUTR"), .bytes = {0, 7, 0, 2}},
    };
    cell_activity active;
    active.set(6);
    active.set(400);
    {
        auto store = make_store(root);
        auto draft = content::model_draft::create(vec3i{chunk::size}, units);
        REQUIRE(draft);
        auto packed = content::encode_chunk({.voxels = draft->read(), .other_sections = opaque});
        REQUIRE(packed);
        content::tile_change change;
        change.put(*content::chunk_slot(coord), std::move(*packed));
        REQUIRE(store->update_tile(content::tile_of_chunk(coord), change));
        stored_world session{store, nullptr, jobs};
        auto* held = session.grid().get_chunk(coord);
        REQUIRE(held != nullptr);
        REQUIRE(held->activity().none());
        const auto before = held->activity_revision();
        held->set_activity(active);
        held->set_activity(active);
        CHECK(held->activity_revision() == before + 1);
        REQUIRE(session.leave_column(column));
        session.move_to_column(column);
        const auto* back = session.grid().find_chunk(coord);
        REQUIRE(back != nullptr);
        CHECK(back->activity() == active);
        CHECK(session.saver().stats().failures == 0);
    }
    {
        stored_world session{reopen_store(root), nullptr, jobs};
        auto* held = session.grid().get_chunk(coord);
        REQUIRE(held != nullptr);
        REQUIRE(held->activity() == active);
        checkpoint_now(session);
        const auto saved = session.saver().stats().chunks_saved;
        CHECK(saved == 0);
        held->set_activity({});
        checkpoint_now(session);
        CHECK(session.saver().stats().chunks_saved == saved + 1);
        CHECK(session.saver().stats().failures == 0);
    }
    const auto store = reopen_store(root);
    const auto read  = store->load_column(column);
    REQUIRE(read);
    REQUIRE(*read);
    const auto packed = (*read)->find(coord.y);
    REQUIRE(packed);
    const auto decoded = content::decode_chunk(*packed, units);
    REQUIRE(decoded);
    CHECK(decoded->other_sections == opaque);
}

TEST_CASE(
    "a checkpoint waits for its interval and writes a chunk once however often it was edited",
    "[storage][checkpoint]"
) {
    const testing::scratch_directory scratch{"world-prepared"};
    task_executor jobs;
    stored_world session{
        make_store(scratch.path() / "world"),
        shallow(),
        jobs
    };
    checkpoint_now(session);
    session.saver().set_interval(60.0F);
    const auto before = session.saver().stats();
    const auto store  = session.saver().store()->stats().tiles_written;
    const auto blasts = ten_chunk_blasts();
    shoot(session.grid(), blasts, tower);
    for (int32 second = 0; second < 50; ++second) {
        session.tick(1.0F);
    }
    session.saver().wait();
    REQUIRE(session.saver().stats().chunks_saved == before.chunks_saved);

    shoot(session.grid(), blasts, voxel{color_ids::gray[8]});
    for (int32 frame = 0; frame < 200; ++frame) {
        session.tick(frame < 11 ? 1.0F : 0.016F);
    }
    session.saver().wait();
    const auto after = session.saver().stats();
    CHECK(after.checkpoints == before.checkpoints + 1);
    CHECK(after.chunks_saved == before.chunks_saved + 10);
    CHECK(session.saver().store()->stats().tiles_written == store + 1);
    CHECK(after.failures == 0);
}

TEST_CASE(
    "a chunk captured by a checkpoint and then unloaded is read back with its edits",
    "[storage][checkpoint]"
) {
    const testing::scratch_directory scratch{"world-prepared"};
    task_executor jobs;
    auto store = make_store(scratch.path() / "world");
    stored_world session{store, shallow(), jobs};
    checkpoint_now(session);
    const auto blasts = ten_chunk_blasts();
    shoot(session.grid(), blasts, tower);
    int32 frames = 0;
    while (!store->is_held({0, 0}) && frames++ < 400) {
        session.tick(0.016F);
    }
    REQUIRE(session.leave_column({0, 0}));
    session.move_to_column({0, 0});
    for (const auto& here : blasts) {
        REQUIRE(voxel_at(session.grid(), here.cells.front()) == tower);
    }
    session.saver().wait();
    session.tick(0.016F);
    REQUIRE_FALSE(store->is_held({0, 0}));
}

TEST_CASE(
    "a world abandoned without a final save keeps its last checkpoint", "[storage][checkpoint]"
) {
    const testing::scratch_directory scratch{"world-checkpoint-crash"};
    const auto root = scratch.path() / "world";
    const auto copy = scratch.path() / "copy";
    task_executor jobs;
    {
        stored_world session{make_store(root), shallow(), jobs};
        const auto blasts = ten_chunk_blasts();
        shoot(session.grid(), blasts, tower);
        checkpoint_now(session);
        session.saver().set_interval(60.0F);
        shoot(session.grid(), blasts, voxel{});
        session.tick(0.016F);
        std::filesystem::copy(root, copy, std::filesystem::copy_options::recursive);
    }
    stored_world after{reopen_store(copy), nullptr, jobs};
    for (const auto& here : ten_chunk_blasts()) {
        for (const vec3i cell : here.cells) {
            REQUIRE(voxel_at(after.grid(), cell) == tower);
        }
    }
}

TEST_CASE(
    "twenty checkpoints of explosions keep the world within its working volume and one copy",
    "[storage][checkpoint]"
) {
    const testing::scratch_directory scratch{"world-checkpoint-growth"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    stored_world session{make_store(root), shallow(), jobs};
    session.saver().set_interval(0.0F);
    const auto blasts = ten_chunk_blasts();
    std::mt19937 random{5};
    std::deque<std::vector<blast>> standing;
    const auto written = session.saver().stats().chunks_saved;
    tile_room peak;
    uint64 working = 0;
    uint64 copy    = 0;
    uint64 early   = 0;
    uint64 late    = 0;
    uint64 before  = room_of(root / "tiles" / content::tile_file_name({0, 0})).live;
    constexpr int32 rounds = 20;
    for (int32 round = 0; round < rounds; ++round) {
        auto fresh = blasts;
        for (auto& here : fresh) {
            for (vec3i& cell : here.cells) {
                const auto draw = random();
                cell            = here.low +
                    vec3i{
                        static_cast<int32>(draw % 64),
                        static_cast<int32>((draw >> 8U) % 64),
                        static_cast<int32>((draw >> 16U) % 64)
                    };
            }
        }
        if (standing.size() == 5) {
            shoot(session.grid(), standing.front(), voxel{});
            standing.pop_front();
        }
        shoot(session.grid(), fresh, tower);
        standing.push_back(std::move(fresh));
        const auto put = session.saver().store()->stats().bytes_written;
        checkpoint_now(session);
        const auto fresh_bytes = session.saver().store()->stats().bytes_written - put;
        working                = std::max(working, before + fresh_bytes);
        copy                   = std::max(copy, fresh_bytes);
        const auto room        = room_of(root / "tiles" / content::tile_file_name({0, 0}));
        peak.live              = std::max(peak.live, room.live);
        peak.bytes             = std::max(peak.bytes, room.bytes);
        before                 = room.live;
        auto& half             = round < rounds / 2 ? early : late;
        half                   = std::max(half, room.bytes);
    }
    CHECK(session.saver().stats().chunks_saved == written + (uint64{rounds} * blasts.size()));
    INFO("largest file " << peak.bytes << ", most live " << peak.live << ", working " << working);
    CHECK(peak.bytes <= working + copy + (blasts.size() * content::tile_page_size));
    REQUIRE(early > 0);
    REQUIRE(late > 0);
    CHECK(late <= early + copy);
    CHECK(session.saver().stats().failures == 0);
}

namespace {

auto bytes_of(
    const std::filesystem::path& file
) -> std::vector<uint8> {
    std::ifstream in{file, std::ios::binary};
    std::vector<uint8> bytes(std::filesystem::file_size(file));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

auto damage(
    const std::filesystem::path& file, std::size_t from, std::size_t count
) -> void {
    auto bytes = bytes_of(file);
    REQUIRE(from + count <= bytes.size());
    for (std::size_t at = from; at < from + count; ++at) {
        bytes[at] ^= 0x5AU;
    }
    std::fstream out{file, std::ios::binary | std::ios::in | std::ios::out};
    REQUIRE(out.is_open());
    out.seekp(static_cast<std::streamoff>(from));
    out.write(
        reinterpret_cast<const char*>(bytes.data() + from), static_cast<std::streamsize>(count)
    );
    REQUIRE(out.good());
}

auto column_place(
    const std::filesystem::path& file, vec2i local
) -> std::size_t {
    const auto opened = content::tile_file::open(
        std::make_unique<content::memory_tile_device>(bytes_of(file)), {0, 0}
    );
    REQUIRE(opened);
    const auto& column =
        opened->index()
            ->columns[static_cast<std::size_t>((local.y * content::tile_chunks) + local.x)];
    REQUIRE(column.bytes > 0);
    return std::size_t{column.pages.first} * content::tile_page_size;
}

}  // namespace

TEST_CASE(
    "a damaged column neither locks the world in loading nor blocks saving its neighbours",
    "[storage][damage]"
) {
    const testing::scratch_directory scratch{"world-damaged-column"};
    const auto root = scratch.path() / "world";
    const auto file = root / "tiles" / content::tile_file_name({0, 0});
    task_executor jobs;
    { stored_world session{make_store(root), shallow(), jobs}; }
    damage(file, column_place(file, {1, 1}), 4);
    const std::array<vec3i, 2> cells{vec3i{20, 3000, 20}, vec3i{84, 3000, 84}};
    {
        stored_world session{reopen_store(root), nullptr, jobs};
        REQUIRE_FALSE(session.status().loading);
        REQUIRE(session.status().visible_ready);
        REQUIRE_FALSE(session.status().near_ready);
        for (const vec2i column : {vec2i{0, 0}, vec2i{1, 0}, vec2i{0, 1}}) {
            CHECK(session.grid().column_levels(column).size() > 0);
        }
        CHECK(session.grid().column_levels({1, 1}).empty());

        auto edit = session.grid().begin_edit();
        REQUIRE(edit);
        for (const vec3i cell : cells) {
            REQUIRE(edit->set_voxel(cell, tower));
        }
        REQUIRE(edit->commit());
        checkpoint_now(session);
        CHECK(session.saver().stats().failures > 0);
        CHECK(session.saver().stats().chunks_saved == 1);
    }
    stored_world after{reopen_store(root), nullptr, jobs};
    CHECK(voxel_at(after.grid(), cells[0]) == tower);
    CHECK(voxel_at(after.grid(), cells[1]) != tower);
}

TEST_CASE(
    "a column that was unreadable for a while keeps its sky after an edit in its air",
    "[storage][damage]"
) {
    const testing::scratch_directory scratch{"world-returned-column"};
    const auto root = scratch.path() / "world";
    const auto file = root / "tiles" / content::tile_file_name({0, 0});
    const vec3i cell{84, 3000, 84};
    task_executor jobs;
    vec3i open_air{100, 0, 100};
    std::optional<uint8> expected;
    {
        stored_world session{make_store(root), shallow(), jobs};
        const auto surface = session.grid().get_surface_voxel_y(open_air.x, open_air.z);
        REQUIRE(surface);
        open_air.y = *surface + 1;
        expected   = sky_at(session.grid(), open_air);
        REQUIRE(expected);
        REQUIRE(*expected > 0);
    }
    const auto place = column_place(file, {1, 1});
    damage(file, place, 4);
    {
        stored_world session{reopen_store(root), nullptr, jobs};
        CHECK(session.grid().column_levels({1, 1}).empty());
        damage(file, place, 4);
        auto edit = session.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(cell, tower));
        REQUIRE(edit->commit());
        checkpoint_now(session);
        REQUIRE(session.saver().stats().failures == 0);
    }
    stored_world after{reopen_store(root), nullptr, jobs};
    CHECK(voxel_at(after.grid(), cell) == tower);
    CHECK(after.grid().get_surface_voxel_y(open_air.x, open_air.z) == open_air.y - 1);
    const auto returned = sky_at(after.grid(), open_air);
    REQUIRE(returned);
    CHECK(int32{*returned} == int32{*expected});
}

TEST_CASE(
    "a tile that cannot be opened does not lock the world in loading", "[storage][damage]"
) {
    const testing::scratch_directory scratch{"world-damaged-tile"};
    const auto root = scratch.path() / "world";
    const auto file = root / "tiles" / content::tile_file_name({0, 0});
    task_executor jobs;
    { stored_world session{make_store(root), shallow(), jobs}; }
    damage(file, 0, 2 * content::tile_page_size);
    stored_world session{reopen_store(root), nullptr, jobs};
    CHECK_FALSE(session.status().loading);
    CHECK_FALSE(session.status().near_ready);
    CHECK_FALSE(session.grid().has_column({0, 0}));
    CHECK(session.grid().column_levels({-1, -1}).size() > 0);
}

TEST_CASE(
    "a tile with a queued save gives its directory only after the save is written",
    "[storage][tiles]"
) {
    const testing::scratch_directory scratch{"world-prepared"};
    auto store = make_store(scratch.path() / "world");
    task_executor jobs;
    const content::tile_coord tile{0, 0};
    const vec3i fresh{2, 50, 2};
    {
        generation_queue first{store, shallow(), jobs};
        REQUIRE(first.request(tile));
        first.wait_idle();
        REQUIRE(first.try_pop());
    }
    generation_queue tiles{store, shallow(), jobs};
    store->hold_writes(tile);
    REQUIRE(tiles.request(tile));
    tiles.wait_idle();
    REQUIRE_FALSE(tiles.try_pop());
    REQUIRE(tiles.is_pending(tile));

    content::tile_change change;
    change.put(
        *content::chunk_slot(fresh),
        {.kind = content::stored_chunk_kind::uniform, .uniform = {.value = tower}, .frame = {}}
    );
    REQUIRE(store->update_tile(tile, change));
    store->release_writes(tile);
    tiles.wait_idle();
    const auto arrival = tiles.try_pop();
    REQUIRE(arrival);
    REQUIRE(arrival->known);
    CHECK_FALSE(arrival->directory.column(2, 2).air().has(fresh.y));
}
