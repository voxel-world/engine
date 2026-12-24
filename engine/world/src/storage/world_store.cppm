export module vw.world.content:storage.store;

import std;

import vw.core;
import :storage.format;
import :storage.tile_index;
import :storage.tile_file;
import :generation.plan;

export namespace vw::content {

class catalog_versions {
public:
    [[nodiscard]] static auto engine_defaults() -> catalog_versions;

    auto set(std::string_view name, catalog_version version) -> void;
    [[nodiscard]] auto find(std::string_view name) const -> std::optional<catalog_version>;
    [[nodiscard]] auto entries() const -> std::span<const catalog_entry>;

    [[nodiscard]] auto check(std::span<const catalog_entry> stored) const
        -> std::expected<void, store_error>;
    [[nodiscard]] auto for_write(std::span<const catalog_entry> stored) const
        -> std::vector<catalog_entry>;

private:
    std::vector<catalog_entry> entries_;
};

inline constexpr std::string_view world_manifest_file = "world.json";
inline constexpr std::string_view world_tiles_folder  = "tiles";
inline constexpr std::string_view world_plans_folder  = "regions";

struct world_manifest {
    tile_format_version format = tile_format_current;
    std::string generator{};
    json::value generator_settings{};

    auto operator==(const world_manifest&) const -> bool = default;
};

[[nodiscard]] auto dump_world_manifest(const world_manifest& manifest) -> std::string;
[[nodiscard]] auto parse_world_manifest(std::string_view text)
    -> std::expected<world_manifest, store_error>;

[[nodiscard]] auto tile_file_name(tile_coord tile) -> std::string;
[[nodiscard]] auto plan_file_name(region_id region) -> std::string;

struct world_store_stats {
    uint64 tiles_read    = 0;
    uint64 tiles_written = 0;
    uint64 bytes_written = 0;
    uint64 largest_tile  = 0;
    uint64 failed_writes = 0;
    std::size_t cached   = 0;
    uint64 cached_bytes  = 0;
};

class world_store {
public:
    using index_ptr  = std::shared_ptr<const tile_index>;
    using column_ptr = std::shared_ptr<const column_data>;

    static constexpr std::size_t default_cache_tiles = 48;

    [[nodiscard]] static auto in_memory(world_manifest manifest, catalog_versions catalogs)
        -> std::shared_ptr<world_store>;
    [[nodiscard]] static auto create_on_disk(
        std::filesystem::path root, world_manifest manifest, catalog_versions catalogs
    ) -> std::expected<std::shared_ptr<world_store>, store_error>;
    [[nodiscard]] static auto open_on_disk(std::filesystem::path root, catalog_versions catalogs)
        -> std::expected<std::shared_ptr<world_store>, store_error>;

    world_store(const world_store&)                    = delete;
    auto operator=(const world_store&) -> world_store& = delete;
    ~world_store();

    [[nodiscard]] auto manifest() const -> const world_manifest&;
    [[nodiscard]] auto on_disk() const -> bool;
    [[nodiscard]] auto root() const -> const std::filesystem::path&;
    [[nodiscard]] auto catalogs() const -> const catalog_versions&;

    [[nodiscard]] auto load_index(tile_coord tile) -> std::expected<index_ptr, store_error>;
    [[nodiscard]] auto load_column(vec2i column) -> std::expected<column_ptr, store_error>;
    [[nodiscard]] auto update_tile(tile_coord tile, const tile_change& change)
        -> std::expected<index_ptr, store_error>;

    [[nodiscard]] auto load_plan(region_id region)
        -> std::expected<std::optional<region_plan>, store_error>;
    [[nodiscard]] auto save_plan(const region_plan& plan) -> std::expected<void, store_error>;

    auto hold_writes(tile_coord tile) -> void;
    auto release_writes(tile_coord tile) -> void;
    [[nodiscard]] auto defer_while_held(tile_coord tile, std::function<void()> resume) -> bool;
    [[nodiscard]] auto is_held(tile_coord tile) const -> bool;

    auto set_cache_tiles(std::size_t tiles) -> void;
    [[nodiscard]] auto stats() const -> world_store_stats;

    struct state;

private:
    explicit world_store(std::unique_ptr<state> held);

    [[nodiscard]] auto update_once_(tile_coord tile, const tile_change& change)
        -> std::expected<index_ptr, store_error>;

    std::unique_ptr<state> state_;
};

}  // namespace vw::content
