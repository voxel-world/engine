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
    auto loaded = tiles.load(coord, [](vec2i) { FAIL("no column should be deferred"); });
    REQUIRE(loaded.status == column_load_status::ready);
    REQUIRE(loaded.column != nullptr);
    std::ranges::sort(loaded.column->chunks, {}, [](const auto& chunk) { return chunk.coord.y; });
    return std::move(loaded.column);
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

auto generated_neighbourhood(
    terrain_generator& generator, vec2i coord
) -> std::array<std::vector<terrain_chunk_draft>, 9> {
    std::array<std::vector<terrain_chunk_draft>, 9> around;
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            terrain_context context{.cx = coord.x + dx, .cz = coord.y + dz};
            generator.generate(context);
            std::ranges::sort(context.chunks, {}, [](const auto& chunk) { return chunk.coord.y; });
            around[static_cast<std::size_t>(((dz + 1) * 3) + dx + 1)] = std::move(context.chunks);
        }
    }
    return around;
}

auto baked_sky(
    std::array<std::vector<terrain_chunk_draft>, 9>& around
) -> std::pair<int32, std::vector<content::light_field>> {
    int32 bottom = std::numeric_limits<int32>::max();
    for (const auto& stack : around) {
        if (!stack.empty()) {
            bottom = std::min(bottom, stack.front().coord.y);
        }
    }
    std::array<std::vector<content::model_view>, 9> stacks;
    for (std::size_t slot = 0; slot < 9; ++slot) {
        if (around[slot].empty()) {
            continue;
        }
        stacks[slot].resize(static_cast<std::size_t>(around[slot].back().coord.y - bottom + 1));
        for (const auto& chunk : around[slot]) {
            stacks[slot][static_cast<std::size_t>(chunk.coord.y - bottom)] = chunk.voxels.read();
        }
    }
    sky_bake_scratch space;
    return {bottom, bake_sky_stacks(stacks, space)};
}

}  // namespace

TEST_CASE(
    "a generated tile is read back from disk without the generator", "[storage][tiles]"
) {
    const testing::scratch_directory scratch{"tile-generator"};
    const auto root = scratch.path() / "world";
    std::unique_ptr<terrain_column_draft> first;
    {
        tile_generator tiles{open_world(root), plains()};
        first = load_now(tiles, {2, 3});
        REQUIRE(tiles.stats().tiles_generated == 1);
    }
    REQUIRE_FALSE(first->chunks.empty());
    for (const auto& chunk : first->chunks) {
        REQUIRE(chunk.sky.has_value());
    }
    REQUIRE(std::filesystem::exists(root / "tiles" / "0.0.vwt"));

    tile_generator offline{reopen_world(root), nullptr};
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
    auto tiles     = tile_generator{content::world_store::in_memory({}, {}), hills()};
    auto reference = hills();
    for (const vec2i coord : {vec2i{0, 0}, vec2i{3, 4}, vec2i{7, 7}}) {
        const auto stored           = load_now(tiles, coord);
        auto around                 = generated_neighbourhood(*reference, coord);
        const auto [bottom, fields] = baked_sky(around);
        for (const auto& chunk : stored->chunks) {
            REQUIRE(chunk.sky.has_value());
            const auto& expected = fields[static_cast<std::size_t>(chunk.coord.y - bottom)];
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
    tile_generator tiles{content::world_store::in_memory({}, {}), plains()};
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
    "a loader defers columns of a tile in progress and still delivers all of them",
    "[storage][tiles]"
) {
    task_executor jobs;
    auto tiles =
        std::make_unique<tile_generator>(content::world_store::in_memory({}, {}), plains());
    auto* view = tiles.get();
    chunk_loader loader{std::move(tiles), jobs};
    std::set<std::pair<int32, int32>> asked;
    for (int32 z = -2; z < 6; ++z) {
        for (int32 x = -2; x < 6; ++x) {
            REQUIRE(loader.request({x, z}));
            asked.insert({x, z});
        }
    }
    loader.wait_idle();
    std::set<std::pair<int32, int32>> delivered;
    while (auto column = loader.try_pop_completed()) {
        delivered.insert({column->coord.x, column->coord.y});
        for (const auto& chunk : column->chunks) {
            REQUIRE(chunk.sky.has_value());
        }
    }
    REQUIRE(delivered == asked);
    REQUIRE(view->stats().tiles_generated == 4);
    REQUIRE(view->stats().failures == 0);
}

TEST_CASE(
    "tile size of the default terrain fits the world budget", "[.][measure][tiles]"
) {
    const testing::scratch_directory scratch{"tile-size"};
    const auto root = scratch.path() / "world";
    perlin_terrain_generator::params terrain{};
    terrain.island = false;
    tile_generator tiles{open_world(root), std::make_unique<perlin_terrain_generator>(terrain)};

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
            std::ifstream file{root / "tiles" / content::tile_file_name(tile), std::ios::binary};
            const std::vector<uint8> bytes{
                std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
            };
            const auto image = content::read_tile_image(bytes);
            REQUIRE(image);
            for (const auto& slot : image->chunks) {
                if (slot.chunk.kind != content::stored_chunk_kind::data) {
                    ++flat_chunks;
                    continue;
                }
                ++data_chunks;
                const auto decoded = content::decode_chunk(slot.chunk, 16);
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
