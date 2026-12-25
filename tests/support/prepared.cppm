export module vw.testing:prepared;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::testing {

enum class prepared_terrain : uint8 {
    shallow,
    rolling,
    hills,
};

inline constexpr std::array prepared_terrains{
    prepared_terrain::shallow,
    prepared_terrain::rolling,
    prepared_terrain::hills,
};

[[nodiscard]] auto prepared_name(prepared_terrain terrain) -> std::string_view;

[[nodiscard]] auto prepared_builder(prepared_terrain terrain) -> std::unique_ptr<ecs::tile_builder>;

[[nodiscard]] auto prepared_catalogs(prepared_terrain terrain) -> content::catalog_versions;

[[nodiscard]] auto prepared_worlds_root() -> std::filesystem::path;

[[nodiscard]] auto prepare_world(prepared_terrain terrain, const std::filesystem::path& root)
    -> std::expected<void, std::string>;

[[nodiscard]] auto open_prepared_world(
    prepared_terrain terrain,
    const std::filesystem::path& into,
    std::span<const content::tile_coord> fresh_tiles = {}
) -> std::expected<std::shared_ptr<content::world_store>, std::string>;

[[nodiscard]] auto prepared_world(prepared_terrain terrain)
    -> std::expected<std::shared_ptr<content::world_store>, std::string>;

}  // namespace vw::testing
