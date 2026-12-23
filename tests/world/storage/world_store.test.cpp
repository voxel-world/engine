#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.testing.scratch;

using namespace vw;
using namespace vw::content;

namespace {

auto sample_manifest() -> world_manifest {
    json::object settings;
    settings.set("seed", json::value{42});
    return {
        .format             = tile_format_current,
        .generator          = "perlin",
        .generator_settings = json::value{std::move(settings)},
    };
}

auto stone_chunk() -> encoded_chunk {
    return {
        .kind    = stored_chunk_kind::uniform,
        .uniform = {.value = voxel{color_id{70}, material_id{2}}, .state = {}, .sky = 0},
        .frame   = {},
    };
}

}  // namespace

TEST_CASE(
    "a world manifest round-trips its generator and refuses another major", "[storage][world]"
) {
    const auto manifest = sample_manifest();
    const auto text     = dump_world_manifest(manifest);
    REQUIRE_FALSE(text.contains("units"));
    const auto parsed = parse_world_manifest(text);
    REQUIRE(parsed);
    REQUIRE(*parsed == manifest);

    auto foreign = manifest;
    foreign.format.major += 1;
    REQUIRE(
        parse_world_manifest(dump_world_manifest(foreign)).error() == store_error::foreign_version
    );
    REQUIRE(parse_world_manifest("{").error() == store_error::malformed);
}

TEST_CASE(
    "a world on disk keeps its tiles across reopening", "[storage][world]"
) {
    const testing::scratch_directory scratch{"world-store"};
    const auto root = scratch.path() / "world";
    {
        auto store = world_store::create_on_disk(
            root, sample_manifest(), catalog_versions::engine_defaults()
        );
        REQUIRE(store);
        REQUIRE((*store)->load_tile({2, -1}).value() == nullptr);
        const auto written =
            (*store)->update_tile({2, -1}, [](tile_image& image) { image.put(17, stone_chunk()); });
        REQUIRE(written);
        REQUIRE((*written)->catalogs.size() == 2);
    }
    REQUIRE(std::filesystem::exists(root / "world.json"));
    REQUIRE(std::filesystem::exists(root / "tiles" / "2.-1.vwt"));

    auto reopened = world_store::open_on_disk(root, catalog_versions::engine_defaults());
    REQUIRE(reopened);
    REQUIRE((*reopened)->manifest() == sample_manifest());
    const auto tile = (*reopened)->load_tile({2, -1});
    REQUIRE(tile);
    REQUIRE(*tile != nullptr);
    REQUIRE((*tile)->find(17) != nullptr);
    REQUIRE((*tile)->find(17)->chunk == stone_chunk());
    REQUIRE((*reopened)->stats().tiles_read == 1);
}

TEST_CASE(
    "opening a folder without world.json reports a missing world", "[storage][world]"
) {
    const testing::scratch_directory scratch{"world-store-missing"};
    const auto store =
        world_store::open_on_disk(scratch.path(), catalog_versions::engine_defaults());
    REQUIRE_FALSE(store);
    REQUIRE(store.error() == store_error::missing_world);
}

TEST_CASE(
    "a tile written with a newer catalog is incompatible and unknown catalogs survive rewrites",
    "[storage][world][catalog]"
) {
    const testing::scratch_directory scratch{"world-store-catalog"};
    const auto root = scratch.path() / "world";
    auto newer      = catalog_versions::engine_defaults();
    newer.set("items", {1, 3});
    newer.set(color_catalog_name, {color_catalog_version.major + 1, 0});
    {
        auto store = world_store::create_on_disk(root, sample_manifest(), newer);
        REQUIRE(store);
        REQUIRE((*store)->update_tile({0, 0}, [](tile_image& image) {
            image.put(1, stone_chunk());
        }));
    }
    {
        auto current = world_store::open_on_disk(root, catalog_versions::engine_defaults());
        REQUIRE(current);
        REQUIRE((*current)->load_tile({0, 0}).error() == store_error::incompatible_catalog);
    }

    auto compatible = catalog_versions::engine_defaults();
    compatible.set(color_catalog_name, {color_catalog_version.major + 1, 0});
    auto store = world_store::open_on_disk(root, compatible);
    REQUIRE(store);
    const auto rewritten =
        (*store)->update_tile({0, 0}, [](tile_image& image) { image.put(2, stone_chunk()); });
    REQUIRE(rewritten);
    const auto& catalogs = (*rewritten)->catalogs;
    const auto items     = std::ranges::find(catalogs, "items", &catalog_entry::name);
    REQUIRE(items != catalogs.end());
    REQUIRE(items->version == catalog_version{1, 3});
}

TEST_CASE(
    "an in-memory world keeps tiles without touching the disk", "[storage][world]"
) {
    auto store = world_store::in_memory(sample_manifest(), catalog_versions::engine_defaults());
    REQUIRE_FALSE(store->on_disk());
    REQUIRE(store->load_tile({5, 5}).value() == nullptr);
    REQUIRE(store->update_tile({5, 5}, [](tile_image& image) { image.put(3, stone_chunk()); }));
    const auto tile = store->load_tile({5, 5});
    REQUIRE(tile);
    REQUIRE((*tile)->find(3) != nullptr);
}

TEST_CASE(
    "concurrent updates of one tile keep every change", "[storage][world]"
) {
    const testing::scratch_directory scratch{"world-store-concurrent"};
    auto store = world_store::create_on_disk(
        scratch.path() / "world", sample_manifest(), catalog_versions::engine_defaults()
    );
    REQUIRE(store);
    std::vector<std::jthread> workers;
    std::atomic<int32> failures{0};
    for (int32 worker = 0; worker < 4; ++worker) {
        workers.emplace_back([&, worker] {
            for (int32 i = 0; i < 8; ++i) {
                const auto slot = static_cast<uint16>((worker * 8) + i);
                if (!(*store)->update_tile({0, 0}, [&](tile_image& image) {
                        image.put(slot, stone_chunk());
                    })) {
                    failures.fetch_add(1);
                }
            }
        });
    }
    workers.clear();
    REQUIRE(failures.load() == 0);
    const auto tile = (*store)->load_tile({0, 0});
    REQUIRE(tile);
    REQUIRE((*tile)->chunks.size() == 32);
}
