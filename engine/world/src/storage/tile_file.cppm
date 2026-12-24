export module vw.world.content:storage.tile_file;

import std;

import vw.core;
import :storage.format;
import :storage.chunk_codec;

export namespace vw::content {

struct stored_slot {
    uint16 slot = 0;
    encoded_chunk chunk{};

    auto operator==(const stored_slot&) const -> bool = default;
};

struct raw_tile_section {
    uint32 tag = 0;
    std::vector<uint8> bytes{};

    auto operator==(const raw_tile_section&) const -> bool = default;
};

inline constexpr std::array<uint8, 4> tile_magic{'V', 'W', 'T', 'F'};

struct tile_image {
    tile_coord coord{};
    tile_format_version version = tile_format_current;
    std::vector<catalog_entry> catalogs{};
    std::vector<stored_slot> chunks{};
    std::optional<region_raster> regions{};
    std::vector<raw_tile_section> other_sections{};

    [[nodiscard]] auto find(uint16 slot) const -> const stored_slot*;
    [[nodiscard]] auto directory() const -> tile_directory;
    auto put(uint16 slot, encoded_chunk chunk) -> void;
    auto erase(uint16 slot) -> void;
    [[nodiscard]] auto stored_bytes() const -> uint64;

    auto operator==(const tile_image&) const -> bool = default;
};

[[nodiscard]] auto write_tile_image(const tile_image& image) -> std::vector<uint8>;

[[nodiscard]] auto read_tile_image(std::span<const uint8> bytes)
    -> std::expected<tile_image, store_error>;

}  // namespace vw::content
