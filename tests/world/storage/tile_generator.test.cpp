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

auto plains() -> std::unique_ptr<terrain_generator> {
    return std::make_unique<perlin_terrain_generator>(testing::level_plains());
}

auto hills() -> std::unique_ptr<terrain_generator> {
    perlin_terrain_generator::params terrain{};
    terrain.world_bottom_y = -128;
    terrain.island         = false;
    return std::make_unique<perlin_terrain_generator>(terrain);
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
    tile_generator& tiles, vec2i coord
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
        REQUIRE(left.sky.has_value() == right.sky.has_value());
        for (int32 z = 0; z < 64; z += 3) {
            for (int32 y = 0; y < 64; y += 3) {
                for (int32 x = 0; x < 64; x += 3) {
                    if (left.voxels.read().voxel_at({x, y, z}) !=
                            right.voxels.read().voxel_at({x, y, z}) ||
                        (left.sky && left.sky->level_at(x, y, z) != right.sky->level_at(x, y, z))) {
                        FAIL("column differs at " << x << " " << y << " " << z);
                    }
                }
            }
        }
    }
}

auto generated_column(
    terrain_generator& generator, vec2i coord
) -> terrain_column_draft {
    terrain_context context{.cx = coord.x, .cz = coord.y};
    generator.generate(context);
    terrain_column_draft column{
        .coord = coord, .chunks = std::move(context.chunks), .solid = std::move(context.solid)
    };
    while (!column.solid.empty()) {
        static_cast<void>(column.chunk_at(column.solid.front().y, default_world_units_per_voxel));
    }
    return column;
}

auto generated_neighbourhood(
    terrain_generator& generator, vec2i coord
) -> std::array<terrain_column_draft, 9> {
    std::array<terrain_column_draft, 9> around;
    int32 top = std::numeric_limits<int32>::lowest();
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            auto column = generated_column(generator, {coord.x + dx, coord.y + dz});
            for (const auto& chunk : column.chunks) {
                top = std::max(top, chunk.coord.y);
            }
            around[static_cast<std::size_t>(((dz + 1) * 3) + dx + 1)] = std::move(column);
        }
    }
    auto& middle = around[4];
    for (int32 y = top; !middle.chunks.empty() && y > middle.chunks.front().coord.y; --y) {
        static_cast<void>(middle.chunk_at(y, default_world_units_per_voxel));
    }
    for (auto& column : around) {
        std::ranges::sort(column.chunks, {}, [](const auto& chunk) { return chunk.coord.y; });
    }
    return around;
}

auto baked_sky(
    std::array<terrain_column_draft, 9>& around
) -> std::pair<int32, std::vector<content::light_field>> {
    int32 bottom = std::numeric_limits<int32>::max();
    for (const auto& column : around) {
        if (!column.chunks.empty()) {
            bottom = std::min(bottom, column.chunks.front().coord.y);
        }
    }
    std::array<std::vector<content::model_view>, 9> stacks;
    for (std::size_t slot = 0; slot < 9; ++slot) {
        const auto& chunks = around[slot].chunks;
        if (chunks.empty()) {
            continue;
        }
        stacks[slot].resize(static_cast<std::size_t>(chunks.back().coord.y - bottom + 1));
        for (const auto& chunk : chunks) {
            stacks[slot][static_cast<std::size_t>(chunk.coord.y - bottom)] = chunk.voxels.read();
        }
    }
    sky_bake_scratch space;
    return {bottom, bake_sky_stacks(stacks, space)};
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

class floating_slab final : public tile_decorator {
public:
    static constexpr int32 level = 10;
    static constexpr int32 low   = 1;
    static constexpr int32 high  = 3;

    auto decorate(
        content::tile_coord, std::span<terrain_column_draft> columns
    ) -> void override {
        for (auto& column : columns) {
            if (column.coord.x < low || column.coord.x > high || column.coord.y < low ||
                column.coord.y > high) {
                continue;
            }
            auto* chunk = column.chunk_at(level, 1);
            REQUIRE(chunk != nullptr);
            for (int32 y = 0; y < 8; ++y) {
                for (int32 z = 0; z < chunk::size; ++z) {
                    for (int32 x = 0; x < chunk::size; ++x) {
                        static_cast<void>(
                            chunk->voxels.set_voxel({x, y, z}, voxel{color_ids::gray[10]})
                        );
                    }
                }
            }
        }
    }
};

auto slab_tile(
    int32 workers
) -> stored_slots {
    task_executor jobs{workers};
    auto store = content::world_store::in_memory({}, {});
    tile_generator tiles{store, plains(), jobs};
    tiles.set_decorator(std::make_shared<floating_slab>());
    REQUIRE(tiles.request({0, 0}));
    tiles.wait_idle();
    REQUIRE(tiles.stats().failures == 0);
    return tile_slots(*store, {0, 0});
}

}  // namespace

TEST_CASE(
    "a tile with an overhang baked on many sky lanes is byte for byte the one-worker tile",
    "[storage][tiles]"
) {
    const auto serial = slab_tile(1);
    REQUIRE_FALSE(serial.empty());
    for (int32 run = 0; run < 4; ++run) {
        REQUIRE(slab_tile(16) == serial);
    }
}

TEST_CASE(
    "dark air under an overhang is a dark directory record, not a chunk", "[storage][tiles]"
) {
    auto file = content::tile_file::open(std::make_unique<content::memory_tile_device>(), {0, 0});
    REQUIRE(file);
    content::tile_change change;
    for (auto& [slot, chunk] : slab_tile(8)) {
        change.put(slot, chunk);
    }
    const auto index = file->commit(change, {});
    REQUIRE(index);
    const auto directory = (*index)->directory();
    int32 dark           = 0;
    for (int32 y = 2; y < floating_slab::level; ++y) {
        const vec3i under{2, y, 2};
        REQUIRE_FALSE(directory.at_chunk(under).data().has(under.y));
        dark += directory.at_chunk(under).is_dark(under.y) ? 1 : 0;
        const vec3i away{6, y, 6};
        REQUIRE_FALSE(directory.at_chunk(away).data().has(away.y));
        REQUIRE_FALSE(directory.at_chunk(away).is_dark(away.y));
    }
    REQUIRE(dark == floating_slab::level - 2);
    REQUIRE(directory.column(2, 2).data().has(floating_slab::level));
}

TEST_CASE(
    "a generated tile is read back from disk without the generator", "[storage][tiles]"
) {
    const testing::scratch_directory scratch{"tile-generator"};
    const auto root = scratch.path() / "world";
    std::unique_ptr<terrain_column_draft> first;
    {
        task_executor jobs;
        tile_generator tiles{open_world(root), plains(), jobs};
        first = load_now(tiles, {2, 3});
        REQUIRE(tiles.stats().tiles_generated == 1);
    }
    REQUIRE_FALSE(first->chunks.empty());
    for (const auto& chunk : first->chunks) {
        REQUIRE(chunk.sky.has_value());
    }
    REQUIRE(std::filesystem::exists(root / "tiles" / "0.0.vwt"));

    task_executor jobs;
    tile_generator offline{reopen_world(root), nullptr, jobs};
    REQUIRE_FALSE(offline.has_generator());
    const auto again = load_now(offline, {2, 3});
    require_same_column(*first, *again);
    REQUIRE(offline.stats().tiles_generated == 0);

    const auto unknown = load_now(offline, {40, 40});
    REQUIRE(unknown->chunks.empty());
}

TEST_CASE(
    "stored sky matches a bake over freshly generated neighbours", "[storage][tiles]"
) {
    task_executor jobs;
    tile_generator tiles{content::world_store::in_memory({}, {}), hills(), jobs};
    auto reference = hills();
    for (const vec2i coord : {vec2i{0, 0}, vec2i{3, 4}, vec2i{7, 7}}) {
        const auto stored           = load_now(tiles, coord);
        auto around                 = generated_neighbourhood(*reference, coord);
        const auto [bottom, fields] = baked_sky(around);
        for (const auto& chunk : stored->chunks) {
            REQUIRE(chunk.sky.has_value());
            const auto level = static_cast<std::size_t>(chunk.coord.y - bottom);
            REQUIRE(level < fields.size());
            const auto& expected = fields[level];
            for (int32 z = 0; z < 64; z += 2) {
                for (int32 y = 0; y < 64; y += 2) {
                    for (const int32 x : {0, 1, 31, 62, 63}) {
                        if (chunk.sky->level_at(x, y, z) != expected.level_at(x, y, z)) {
                            FAIL(
                                "sky differs in column "
                                << coord.x << " " << coord.y << " at " << x << " " << y << " " << z
                            );
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE(
    "a neighbouring tile takes its ring from the file and its edge from the cache",
    "[storage][tiles]"
) {
    task_executor jobs;
    tile_generator tiles{content::world_store::in_memory({}, {}), plains(), jobs};
    static_cast<void>(load_now(tiles, {0, 0}));
    const auto before = tiles.stats();
    REQUIRE(before.ring_generated == 36);
    REQUIRE(before.ring_from_files == 0);

    static_cast<void>(load_now(tiles, {8, 0}));
    const auto after = tiles.stats();
    REQUIRE(after.tiles_generated == 2);
    REQUIRE(after.ring_from_files == 8);
    REQUIRE(after.ring_from_cache - before.ring_from_cache == 4);
    REQUIRE(after.inner_from_cache == 8);
}

TEST_CASE(
    "tiles requested together are each delivered once", "[storage][tiles]"
) {
    task_executor jobs;
    tile_generator tiles{content::world_store::in_memory({}, {}), plains(), jobs};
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
        tile_generator tiles{store, hills(), jobs};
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
    perlin_terrain_generator::params terrain{};
    terrain.island = false;
    REQUIRE(terrain.world_bottom_y <= content::world_chunk_min_y * content::stored_chunk_side);

    task_executor jobs;
    auto store = content::world_store::in_memory({}, {});
    tile_generator tiles{store, std::make_unique<perlin_terrain_generator>(terrain), jobs};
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
    for (const auto& chunk : column->chunks) {
        if (chunk.coord.y < -16) {
            REQUIRE(chunk.sky.has_value());
            REQUIRE(chunk.sky->is_uniform());
            REQUIRE(chunk.sky->uniform_level() == 0);
        }
    }
}

TEST_CASE(
    "tile size of the default terrain fits the world budget", "[.][measure][tiles]"
) {
    const testing::scratch_directory scratch{"tile-size"};
    const auto root = scratch.path() / "world";
    perlin_terrain_generator::params terrain{};
    terrain.island = false;
    task_executor jobs;
    tile_generator tiles{
        open_world(root), std::make_unique<perlin_terrain_generator>(terrain), jobs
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
        uint64 with_sky    = 0;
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
                const light_field* sky = decoded->sky ? &*decoded->sky : nullptr;
                voxels_only += size_of({.voxels = view});
                with_sky += size_of({.voxels = view, .sky = sky});
                const auto timed = std::chrono::steady_clock::now();
                everything += size_of(
                    {.voxels   = view,
                     .sky      = sky,
                     .cover    = &decoded->cover,
                     .fixtures = decoded->fixtures}
                );
                encoding += std::chrono::steady_clock::now() - timed;
            }
        }
        const auto per_tile = [&](uint64 bytes) {
            return static_cast<float64>(bytes) / static_cast<float64>(picked.size()) / 1024.0;
        };
        std::println(
            "level {}: {} data and {} flat chunks; voxels {:.1f} KiB, sky {:.1f} KiB, cover and "
            "fixtures {:.1f} KiB per tile, {:.3f} ms per chunk",
            level,
            data_chunks,
            flat_chunks,
            per_tile(voxels_only),
            per_tile(with_sky - voxels_only),
            per_tile(everything - with_sky),
            std::chrono::duration<float64, std::milli>(encoding).count() /
                static_cast<float64>(std::max(data_chunks, 1U))
        );
    }
    REQUIRE(world_gib < 5.0);
}
