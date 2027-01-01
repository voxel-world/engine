module vw.testing;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.testing.scratch;

namespace vw::testing {

namespace {

struct prepared_spec {
    std::string_view name;
    game::terrain_params params;
    int32 units_per_voxel = ecs::default_world_units_per_voxel;
    bool engine_catalogs  = false;
    vec2i low_tile{};
    vec2i high_tile{};
};

auto spec_of(
    prepared_terrain terrain
) -> prepared_spec {
    game::terrain_params params{};
    switch (terrain) {
        case prepared_terrain::shallow:
            params.world_bottom_y = -128;
            params.plants         = false;
            return {
                .name            = "shallow",
                .params          = params,
                .units_per_voxel = ecs::default_world_units_per_voxel,
                .engine_catalogs = true,
                .low_tile        = {-1, -1},
                .high_tile       = {1, 1},
            };
        case prepared_terrain::rolling:
            params.world_bottom_y = -192;
            return {
                .name            = "rolling",
                .params          = params,
                .units_per_voxel = 8,
                .engine_catalogs = false,
                .low_tile        = {-1, -1},
                .high_tile       = {1, 1},
            };
        case prepared_terrain::hills:
            params.world_bottom_y = -192;
            params.biomes         = {game::hills_biome{}};
            params.plants         = false;
            return {
                .name            = "hills",
                .params          = params,
                .units_per_voxel = 8,
                .engine_catalogs = false,
                .low_tile        = {-1, -1},
                .high_tile       = {1, 1},
            };
    }
    std::unreachable();
}

auto catalogs_of(
    const prepared_spec& spec
) -> content::catalog_versions {
    return spec.engine_catalogs ?
        content::catalog_versions::engine_defaults() :
        content::catalog_versions{};
}

auto manifest_of() -> content::world_manifest {
    return {.generator = "perlin"};
}

}  // namespace

auto prepared_name(
    prepared_terrain terrain
) -> std::string_view {
    return spec_of(terrain).name;
}

auto prepared_builder(
    prepared_terrain terrain
) -> std::unique_ptr<ecs::tile_builder> {
    return std::make_unique<game::overworld_tile_builder>(
        spec_of(terrain).params, game::world_settings{.region_radius = std::nullopt}
    );
}

auto prepared_catalogs(
    prepared_terrain terrain
) -> content::catalog_versions {
    return catalogs_of(spec_of(terrain));
}

auto prepared_worlds_root() -> std::filesystem::path {
    return std::filesystem::path{VW_PREPARED_WORLDS_DIR};
}

auto prepare_world(
    prepared_terrain terrain, const std::filesystem::path& root
) -> std::expected<void, std::string> {
    const auto spec = spec_of(terrain);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root.parent_path(), ignored);
    auto store = content::world_store::create_on_disk(root, manifest_of(), catalogs_of(spec));
    if (!store) {
        return std::unexpected{
            std::format("cannot create the {} world at {}", spec.name, root.string())
        };
    }
    task_executor jobs;
    ecs::generation_queue tiles{*store, prepared_builder(terrain), jobs, spec.units_per_voxel};
    uint64 asked = 0;
    for (int32 z = spec.low_tile.y; z <= spec.high_tile.y; ++z) {
        for (int32 x = spec.low_tile.x; x <= spec.high_tile.x; ++x) {
            if (tiles.request({x, z})) {
                ++asked;
            }
        }
    }
    tiles.wait_idle();
    uint64 arrived = 0;
    while (const auto arrival = tiles.try_pop()) {
        arrived += arrival->known ? 1 : 0;
    }
    if (arrived != asked || tiles.stats().failures != 0) {
        return std::unexpected{
            std::format("the {} world got {} of {} tiles", spec.name, arrived, asked)
        };
    }
    return {};
}

auto open_prepared_world(
    prepared_terrain terrain,
    const std::filesystem::path& into,
    std::span<const content::tile_coord> fresh_tiles
) -> std::expected<std::shared_ptr<content::world_store>, std::string> {
    const auto spec   = spec_of(terrain);
    const auto source = prepared_worlds_root() / spec.name;
    std::error_code failed;
    if (std::filesystem::is_directory(source, failed)) {
        std::filesystem::copy(source, into, std::filesystem::copy_options::recursive, failed);
        if (failed) {
            return std::unexpected{std::format(
                "cannot copy the prepared {} world to {}: {}",
                spec.name,
                into.string(),
                failed.message()
            )};
        }
    } else if (auto made = prepare_world(terrain, into); !made) {
        return std::unexpected{made.error()};
    }
    for (const auto tile : fresh_tiles) {
        std::filesystem::remove(into / "tiles" / content::tile_file_name(tile), failed);
        if (failed) {
            return std::unexpected{
                std::format("cannot drop a prepared tile: {}", failed.message())
            };
        }
    }
    auto store = content::world_store::open_on_disk(into, catalogs_of(spec));
    if (!store) {
        return std::unexpected{std::format("cannot open the prepared {} world", spec.name)};
    }
    return *store;
}

auto prepared_world(
    prepared_terrain terrain
) -> std::expected<std::shared_ptr<content::world_store>, std::string> {
    static const scratch_directory copies{"prepared-worlds"};
    static std::atomic<uint32> taken{0};
    const auto into = copies.path() / std::format("{}-{}", prepared_name(terrain), taken++);
    return open_prepared_world(terrain, into);
}

}  // namespace vw::testing
