export module vw.world.content:storage.tile_index;

import std;

import vw.core;
import :storage.format;
import :storage.chunk_codec;
import :storage.pages;

export namespace vw::content {

inline constexpr uint32 tile_page_size  = 4096;
inline constexpr uint32 tile_head_pages = 2;

inline constexpr std::array<uint8, 4> tile_magic{'V', 'W', 'T', 'F'};

struct raw_tile_section {
    uint32 tag = 0;
    std::vector<uint8> bytes{};

    auto operator==(const raw_tile_section&) const -> bool = default;
};

struct stored_frame {
    int32 level   = 0;
    uint32 offset = 0;
    uint32 size   = 0;

    auto operator==(const stored_frame&) const -> bool = default;
};

struct uniform_run {
    int32 low  = 0;
    int32 high = 0;
    uniform_chunk value{};

    auto operator==(const uniform_run&) const -> bool = default;
};

struct stored_column {
    page_run pages{};
    uint32 bytes    = 0;
    uint64 checksum = 0;
    uint32 top_bytes = 0;
    std::vector<stored_frame> frames{};
    std::vector<uniform_run> uniform{};

    [[nodiscard]] auto find_frame(int32 level) const -> const stored_frame*;
    [[nodiscard]] auto find_uniform(int32 level) const -> const uniform_chunk*;
    [[nodiscard]] auto levels() const -> level_set;

    auto operator==(const stored_column&) const -> bool = default;
};

// см. docs/architecture/world.md#файл-тайла
struct tile_index {
    tile_coord coord{};
    uint64 generation = 0;
    page_run pages{};
    std::vector<catalog_entry> catalogs{};
    std::array<stored_column, static_cast<std::size_t>(tile_chunks * tile_chunks)> columns{};
    std::optional<region_raster> regions{};
    std::vector<raw_tile_section> other_sections{};

    [[nodiscard]] auto column_of(uint16 slot) const -> const stored_column&;
    [[nodiscard]] auto holds(uint16 slot) const -> bool;
    [[nodiscard]] auto directory() const -> tile_directory;
    [[nodiscard]] auto chunk_count() const -> uint32;
    [[nodiscard]] auto stored_bytes() const -> uint64;

    auto operator==(const tile_index&) const -> bool = default;
};

struct tile_root {
    tile_coord coord{};
    uint64 generation = 0;
    page_run index{};
    uint32 index_bytes    = 0;
    uint64 index_checksum = 0;

    auto operator==(const tile_root&) const -> bool = default;
};

[[nodiscard]] auto write_tile_root(const tile_root& root) -> std::vector<uint8>;
[[nodiscard]] auto read_tile_root(std::span<const uint8> page)
    -> std::expected<tile_root, store_error>;

[[nodiscard]] auto write_tile_index(const tile_index& index) -> std::vector<uint8>;
[[nodiscard]] auto read_tile_index(const tile_root& root, std::span<const uint8> bytes)
    -> std::expected<tile_index, store_error>;

}  // namespace vw::content
