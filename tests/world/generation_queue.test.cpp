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

auto plains() -> std::unique_ptr<tile_builder> {
    return std::make_unique<overworld_tile_builder>(
        testing::level_plains(), world_settings{.region_radius = std::nullopt}
    );
}

auto hills() -> std::unique_ptr<tile_builder> {
    terrain_params terrain{};
    terrain.world_bottom_y = -128;
    return std::make_unique<overworld_tile_builder>(
        terrain, world_settings{.region_radius = std::nullopt}
    );
}

auto open_world(
    const std::filesystem::path& root
) -> std::shared_ptr<content::world_store> {
    auto store = content::world_store::create_on_disk(
        root, {.generator = "perlin"}, content::catalog_versions::engine_defaults()
    );
    REQUIRE(store);
    return *store;
}

auto reopen_world(
    const std::filesystem::path& root
) -> std::shared_ptr<content::world_store> {
    auto store =
        content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
    REQUIRE(store);
    return *store;
}

auto load_now(
    generation_queue& tiles, vec2i coord
) -> std::unique_ptr<terrain_column_draft> {
    const auto tile = content::tile_of_column(coord);
    static_cast<void>(tiles.request(tile));
    tiles.wait_idle();
    while (tiles.try_pop()) {}
    auto column   = std::make_unique<terrain_column_draft>();
    column->coord = coord;
    auto stored   = tiles.store()->load_column(coord);
    REQUIRE(stored);
    if (!*stored) {
        return column;
    }
    for (int32 y = content::world_chunk_min_y; y <= content::world_chunk_max_y; ++y) {
        auto decoded =
            decode_stored_chunk(**stored, {coord.x, y, coord.y}, default_world_units_per_voxel);
        REQUIRE(decoded);
        if (*decoded) {
            column->chunks.push_back(std::move(**decoded));
        }
    }
    return column;
}

auto require_same_column(
    const terrain_column_draft& expected, const terrain_column_draft& actual
) -> void {
    REQUIRE(actual.chunks.size() == expected.chunks.size());
    for (std::size_t i = 0; i < expected.chunks.size(); ++i) {
        const auto& left  = expected.chunks[i];
        const auto& right = actual.chunks[i];
        REQUIRE(left.coord == right.coord);
        for (int32 z = 0; z < 64; z += 3) {
            for (int32 y = 0; y < 64; y += 3) {
                for (int32 x = 0; x < 64; x += 3) {
                    if (left.voxels.read().voxel_at({x, y, z}) !=
                        right.voxels.read().voxel_at({x, y, z})) {
                        FAIL("column differs at " << x << " " << y << " " << z);
                    }
                }
            }
        }
    }
}

using stored_slots = std::map<uint16, content::encoded_chunk>;

auto tile_slots(
    content::world_store& store, content::tile_coord tile
) -> stored_slots {
    stored_slots slots;
    for (int32 z = 0; z < content::tile_chunks; ++z) {
        for (int32 x = 0; x < content::tile_chunks; ++x) {
            const vec2i coord = (tile * content::tile_chunks) + vec2i{x, z};
            const auto column = store.load_column(coord);
            REQUIRE(column);
            REQUIRE(*column);
            (*column)->layout().levels().for_each([&](int32 level) {
                slots.emplace(
                    *content::chunk_slot({coord.x, level, coord.y}), *(*column)->find(level)
                );
            });
        }
    }
    return slots;
}

constexpr std::string_view slab_kind = "test.slab";
constexpr content::plan_box slab_box{.low = {-90, 640, -70}, .high = {210, 647, 190}};

auto slab_voxel(
    vec3i at
) -> voxel {
    return voxel{color_ids::gray[static_cast<uint8>(4 + (((at.x + at.z) % 7 + 7) % 7))]};
}

class slab_shape final : public object_shape {
public:
    [[nodiscard]] auto touches(
        vec3i chunk
    ) const -> bool override {
        return slab_box.meets(chunk * chunk::size, (chunk * chunk::size) + vec3i{chunk::size - 1});
    }

    auto fill(
        terrain_chunk_draft& chunk
    ) const -> void override {
        const vec3i corner = chunk.coord * chunk::size;
        for (int32 y = 0; y < chunk::size; ++y) {
            for (int32 z = 0; z < chunk::size; ++z) {
                for (int32 x = 0; x < chunk::size; ++x) {
                    const vec3i at = corner + vec3i{x, y, z};
                    if (slab_box.meets(at, at)) {
                        static_cast<void>(chunk.voxels.set_voxel({x, y, z}, slab_voxel(at)));
                    }
                }
            }
        }
    }
};

class slab_builder final : public object_builder {
public:
    [[nodiscard]] auto shape_of(
        const content::placed_object&
    ) const -> std::shared_ptr<const object_shape> override {
        return std::make_shared<const slab_shape>();
    }
};

class one_region final : public world_layout {
public:
    [[nodiscard]] auto regions_near(
        content::tile_coord
    ) const -> std::vector<content::region_id> override {
        return {7};
    }

    [[nodiscard]] auto region_at(
        vec2i
    ) const -> content::region_id override {
        return 7;
    }
};

class slab_planner final : public region_planner {
public:
    explicit slab_planner(
        std::atomic<int32>* plans = nullptr
    )
        : plans_{plans} {}

    [[nodiscard]] auto plan(
        content::region_id region
    ) const -> content::region_plan override {
        if (plans_ != nullptr) {
            plans_->fetch_add(1);
        }
        return {
            .region  = region,
            .objects = {{.kind = std::string{slab_kind}, .bounds = slab_box}},
            .ground  = {},
        };
    }

private:
    std::atomic<int32>* plans_;
};

auto slab_levels(
    std::unique_ptr<tile_builder> ground, std::atomic<int32>* plans = nullptr
) -> generation_levels {
    generation_levels levels{std::move(ground)};
    levels.layout  = std::make_shared<const one_region>();
    levels.planner = std::make_shared<const slab_planner>(plans);
    levels.objects.add(std::string{slab_kind}, std::make_shared<const slab_builder>());
    return levels;
}

auto slab_tile(
    int32 workers
) -> stored_slots {
    task_executor jobs{workers};
    auto store = content::world_store::in_memory({}, {});
    generation_queue tiles{store, slab_levels(plains()), jobs};
    REQUIRE(tiles.request({0, 0}));
    tiles.wait_idle();
    REQUIRE(tiles.stats().failures == 0);
    return tile_slots(*store, {0, 0});
}

}  // namespace

TEST_CASE(
    "a tile with an object built by many workers is byte for byte the one-worker tile",
    "[storage][tiles]"
) {
    const auto serial = slab_tile(1);
    REQUIRE_FALSE(serial.empty());
    for (int32 run = 0; run < 4; ++run) {
        REQUIRE(slab_tile(16) == serial);
    }
}

TEST_CASE(
    "a generated column stores the topmost solid voxel of every cell", "[storage][tiles][tops]"
) {
    task_executor jobs;
    auto store = content::world_store::in_memory({}, {});
    generation_queue tiles{store, slab_levels(hills()), jobs};
    REQUIRE(tiles.request({0, 0}));
    tiles.wait_idle();
    for (const vec2i coord : {vec2i{0, 0}, vec2i{1, 1}, vec2i{7, 6}}) {
        const auto column = store->load_column(coord);
        REQUIRE(column);
        REQUIRE(*column);
        REQUIRE_FALSE((*column)->top_bytes().empty());
        const auto stored = (*column)->tops();
        REQUIRE(stored);
        const auto drafts = load_now(tiles, coord);
        for (int32 z = 0; z < chunk::size; ++z) {
            for (int32 x = 0; x < chunk::size; ++x) {
                int32 top = content::top_map::none;
                for (const auto& draft : drafts->chunks) {
                    const auto view = draft.voxels.read();
                    for (int32 y = chunk::size - 1; y >= 0; --y) {
                        if (!view.voxel_at({x, y, z}).is_empty()) {
                            top = std::max(top, (draft.coord.y * chunk::size) + y);
                            break;
                        }
                    }
                }
                if (stored->at(x, z) != top) {
                    FAIL("top at " << x << " " << z << ": " << stored->at(x, z) << " not " << top);
                }
            }
        }
    }
}

TEST_CASE(
    "an object over several tiles is whole whatever order its tiles are built in",
    "[storage][tiles][regions]"
) {
    const auto build = [](std::vector<content::tile_coord> order, int32 workers) {
        task_executor jobs{workers};
        auto store = content::world_store::in_memory({}, {});
        for (const auto tile : order) {
            generation_queue tiles{store, slab_levels(plains()), jobs};
            REQUIRE(tiles.request(tile));
            tiles.wait_idle();
            REQUIRE(tiles.stats().failures == 0);
        }
        return store;
    };
    const auto store = build({{0, 0}, {-1, 0}, {0, -1}, {-1, -1}}, 1);
    const auto other = build({{-1, -1}, {0, -1}, {-1, 0}, {0, 0}}, 8);
    for (const content::tile_coord tile :
         {vec2i{0, 0}, vec2i{-1, 0}, vec2i{0, -1}, vec2i{-1, -1}}) {
        REQUIRE(tile_slots(*store, tile) == tile_slots(*other, tile));
    }

    const int32 level = slab_box.low.y / chunk::size;
    for (int32 cz = -2; cz <= 2; ++cz) {
        for (int32 cx = -2; cx <= 3; ++cx) {
            const auto column = store->load_column({cx, cz});
            REQUIRE(column);
            REQUIRE(*column);
            auto chunk =
                decode_stored_chunk(**column, {cx, level, cz}, default_world_units_per_voxel);
            REQUIRE(chunk);
            REQUIRE(*chunk);
            const auto view = (**chunk).voxels.read();
            for (int32 z = 0; z < chunk::size; ++z) {
                for (int32 x = 0; x < chunk::size; ++x) {
                    const vec3i at{(cx * chunk::size) + x, slab_box.low.y, (cz * chunk::size) + z};
                    const voxel wanted = slab_box.meets(at, at) ? slab_voxel(at) : voxel{};
                    if (view.voxel_at({x, 0, z}) != wanted) {
                        FAIL("slab differs at " << at.x << " " << at.z);
                    }
                }
            }
        }
    }
}

TEST_CASE(
    "a region is planned once, kept beside the tiles and read back after a restart",
    "[storage][tiles][regions]"
) {
    const testing::scratch_directory scratch{"region-plan"};
    const auto root = scratch.path() / "world";
    std::atomic<int32> plans{0};
    {
        task_executor jobs;
        generation_queue tiles{open_world(root), slab_levels(plains(), &plans), jobs};
        for (const content::tile_coord tile : {vec2i{0, 0}, vec2i{-1, 0}, vec2i{0, -1}}) {
            REQUIRE(tiles.request(tile));
        }
        tiles.wait_idle();
        REQUIRE(tiles.stats().tiles_generated == 3);
        REQUIRE(tiles.stats().regions_planned == 1);
    }
    REQUIRE(plans.load() == 1);
    const auto file = root / "regions" / "7.plan";
    REQUIRE(std::filesystem::exists(file));

    const auto visit = [&](content::tile_coord tile) {
        task_executor jobs;
        generation_queue tiles{reopen_world(root), slab_levels(plains(), &plans), jobs};
        REQUIRE(tiles.request(tile));
        tiles.wait_idle();
        REQUIRE(tiles.stats().failures == 0);
        return tiles.stats();
    };
    REQUIRE(visit({-1, -1}).regions_read == 1);
    REQUIRE(plans.load() == 1);

    std::filesystem::resize_file(file, std::filesystem::file_size(file) - 3);
    REQUIRE(visit({1, 1}).regions_planned == 1);
    REQUIRE(plans.load() == 2);
    REQUIRE(visit({2, 1}).regions_read == 1);
}

TEST_CASE(
    "a region plan survives the round trip and a broken one is refused", "[storage][regions]"
) {
    const content::region_plan plan{
        .region = 513,
        .objects =
            {{.kind     = "castle",
              .seed     = 0xDEADBEEFCAFEF00DULL,
              .bounds   = {.low = {-5, -400, 7}, .high = {300, 60, 319}},
              .rotation = 3,
              .numbers  = {1, -2, 3}},
             {.kind = "empty"}},
        .ground = {
            {.low = {1, 2}, .high = {3, 4}, .level = -17, .blend = 9},
            {.low = {-8, -8}, .high = {0, 0}}
        },
    };
    const auto bytes = content::encode_region_plan(plan);
    const auto back  = content::decode_region_plan(bytes);
    REQUIRE(back);
    REQUIRE(*back == plan);

    for (std::size_t size = 0; size < bytes.size(); ++size) {
        REQUIRE_FALSE(content::decode_region_plan(std::span{bytes}.first(size)));
    }
    for (std::size_t at = 0; at < bytes.size(); ++at) {
        auto broken = bytes;
        broken[at] ^= 0x10U;
        REQUIRE_FALSE(content::decode_region_plan(broken));
    }
}

TEST_CASE(
    "a generated tile is read back from disk without the generator", "[storage][tiles]"
) {
    const testing::scratch_directory scratch{"tile-generator"};
    const auto root = scratch.path() / "world";
    std::unique_ptr<terrain_column_draft> first;
    {
        task_executor jobs;
        generation_queue tiles{open_world(root), plains(), jobs};
        first = load_now(tiles, {2, 3});
        REQUIRE(tiles.stats().tiles_generated == 1);
    }
    REQUIRE_FALSE(first->chunks.empty());
    REQUIRE(std::filesystem::exists(root / "tiles" / "0.0.vwt"));

    task_executor jobs;
    generation_queue offline{reopen_world(root), nullptr, jobs};
    REQUIRE_FALSE(offline.has_generator());
    const auto again = load_now(offline, {2, 3});
    require_same_column(*first, *again);
    REQUIRE(offline.stats().tiles_generated == 0);

    const auto unknown = load_now(offline, {40, 40});
    REQUIRE(unknown->chunks.empty());
}

TEST_CASE(
    "tiles requested together are each delivered once", "[storage][tiles]"
) {
    task_executor jobs;
    generation_queue tiles{content::world_store::in_memory({}, {}), plains(), jobs};
    std::set<std::pair<int32, int32>> asked;
    for (int32 z = -1; z <= 0; ++z) {
        for (int32 x = -1; x <= 0; ++x) {
            REQUIRE(tiles.request({x, z}));
            REQUIRE_FALSE(tiles.request({x, z}));
            asked.insert({x, z});
        }
    }
    tiles.wait_idle();
    std::set<std::pair<int32, int32>> delivered;
    while (auto arrival = tiles.try_pop()) {
        REQUIRE(arrival->known);
        REQUIRE(arrival->generated);
        REQUIRE(arrival->directory.data_count() > 0);
        REQUIRE(delivered.insert({arrival->tile.x, arrival->tile.y}).second);
    }
    REQUIRE(delivered == asked);
    REQUIRE(tiles.stats().tiles_generated == 4);
    REQUIRE(tiles.stats().failures == 0);
    REQUIRE(tiles.pending_count() == 0);
}

TEST_CASE(
    "a tile generated in parallel is byte for byte the one generated on one worker",
    "[storage][tiles]"
) {
    const auto generate = [](int32 workers) {
        task_executor jobs{workers};
        auto store = content::world_store::in_memory({}, {});
        generation_queue tiles{store, hills(), jobs};
        REQUIRE(tiles.request({1, -1}));
        tiles.wait_idle();
        return tile_slots(*store, {1, -1});
    };
    const auto serial   = generate(1);
    const auto parallel = generate(8);
    REQUIRE_FALSE(serial.empty());
    REQUIRE(serial == parallel);
}

TEST_CASE(
    "deep rock is stored as uniform records and the chunk count does not grow with depth",
    "[storage][tiles]"
) {
    terrain_params terrain{};
    REQUIRE(terrain.world_bottom_y <= content::world_chunk_min_y * content::stored_chunk_side);

    task_executor jobs;
    auto store = content::world_store::in_memory({}, {});
    generation_queue tiles{
        store,
        std::make_unique<overworld_tile_builder>(
            terrain, world_settings{.region_radius = std::nullopt}
        ),
        jobs
    };
    const auto column = load_now(tiles, {3, 3});

    int32 data = 0;
    int32 deep = 0;
    for (const auto& [slot, chunk] : tile_slots(*store, {0, 0})) {
        const auto coord = content::chunk_of_slot({0, 0}, slot);
        if (coord.x != 3 || coord.z != 3) {
            continue;
        }
        if (chunk.kind == content::stored_chunk_kind::data) {
            ++data;
        } else if (coord.y < -16) {
            ++deep;
        }
    }
    REQUIRE(deep > 32);
    REQUIRE(data < 24);
    REQUIRE(column->chunks.front().coord.y == content::world_chunk_min_y);
}

TEST_CASE(
    "tile size of the default terrain fits the world budget", "[.][measure][tiles]"
) {
    const testing::scratch_directory scratch{"tile-size"};
    const auto root = scratch.path() / "world";
    terrain_params terrain{};
    task_executor jobs;
    generation_queue tiles{
        open_world(root),
        std::make_unique<overworld_tile_builder>(
            terrain, world_settings{.region_radius = std::nullopt}
        ),
        jobs
    };

    constexpr std::array<content::tile_coord, 8> picked{
        {{0, 0}, {5, 3}, {-7, 2}, {12, -9}, {20, 20}, {-15, -15}, {31, -4}, {-2, 27}}
    };
    const auto started = std::chrono::steady_clock::now();
    for (const auto tile : picked) {
        static_cast<void>(
            load_now(tiles, {tile.x * content::tile_chunks, tile.y * content::tile_chunks})
        );
    }
    const auto seconds =
        std::chrono::duration<float64>(std::chrono::steady_clock::now() - started).count();

    uint64 total   = 0;
    uint64 largest = 0;
    for (const auto tile : picked) {
        const auto file = root / "tiles" / content::tile_file_name(tile);
        REQUIRE(std::filesystem::exists(file));
        const uint64 bytes = std::filesystem::file_size(file);
        total += bytes;
        largest = std::max(largest, bytes);
    }
    const float64 average   = static_cast<float64>(total) / static_cast<float64>(picked.size());
    const float64 world_gib = average * 64.0 * 64.0 / (1024.0 * 1024.0 * 1024.0);
    std::println(
        "tiles {}: average {:.1f} KiB, largest {:.1f} KiB, 64x64 world {:.2f} GiB, {:.2f} s per "
        "tile",
        picked.size(),
        average / 1024.0,
        static_cast<float64>(largest) / 1024.0,
        world_gib,
        seconds / static_cast<float64>(picked.size())
    );
    for (const int32 level : {3, 9, 15}) {
        uint64 voxels_only = 0;
        uint64 everything  = 0;
        uint32 data_chunks = 0;
        uint32 flat_chunks = 0;
        std::chrono::steady_clock::duration encoding{};
        for (const auto tile : picked) {
            for (const auto& [slot, chunk] : tile_slots(*tiles.store(), tile)) {
                if (chunk.kind != content::stored_chunk_kind::data) {
                    ++flat_chunks;
                    continue;
                }
                ++data_chunks;
                const auto decoded = content::decode_chunk(chunk, 16);
                REQUIRE(decoded);
                const auto view    = decoded->voxels.read();
                const auto size_of = [&](content::chunk_source source) {
                    source.compression_level = level;
                    const auto encoded       = content::encode_chunk(source);
                    REQUIRE(encoded);
                    return static_cast<uint64>(encoded->frame.size());
                };
                voxels_only += size_of({.voxels = view});
                const auto timed = std::chrono::steady_clock::now();
                everything += size_of(
                    {.voxels = view, .cover = &decoded->cover, .fixtures = decoded->fixtures}
                );
                encoding += std::chrono::steady_clock::now() - timed;
            }
        }
        const auto per_tile = [&](uint64 bytes) {
            return static_cast<float64>(bytes) / static_cast<float64>(picked.size()) / 1024.0;
        };
        std::println(
            "level {}: {} data and {} flat chunks; voxels {:.1f} KiB, cover and "
            "fixtures {:.1f} KiB per tile, {:.3f} ms per chunk",
            level,
            data_chunks,
            flat_chunks,
            per_tile(voxels_only),
            per_tile(everything - voxels_only),
            std::chrono::duration<float64, std::milli>(encoding).count() /
                static_cast<float64>(std::max(data_chunks, 1U))
        );
    }
    REQUIRE(world_gib < 5.0);
}
