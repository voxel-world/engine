export module vw.world.content:storage.format;

import std;

import vw.core;

export namespace vw::content {

using tile_coord = vec2i;

inline constexpr int32 tile_chunks        = 8;
inline constexpr int32 world_chunk_min_y  = -64;
inline constexpr int32 world_chunk_max_y  = 63;
inline constexpr int32 world_chunk_levels = world_chunk_max_y - world_chunk_min_y + 1;
inline constexpr int32 tile_slot_count    = tile_chunks * tile_chunks * world_chunk_levels;

struct tile_format_version {
    uint16 major = 0;
    uint16 minor = 0;

    auto operator==(const tile_format_version&) const -> bool = default;
};

inline constexpr tile_format_version tile_format_current{1, 0};

[[nodiscard]] constexpr auto tile_floor_div(
    int32 value, int32 divisor
) -> int32 {
    return value >= 0 ? value / divisor : ((value + 1) / divisor) - 1;
}

[[nodiscard]] constexpr auto tile_of_column(
    vec2i column
) -> tile_coord {
    return {tile_floor_div(column.x, tile_chunks), tile_floor_div(column.y, tile_chunks)};
}

[[nodiscard]] constexpr auto tile_of_chunk(
    vec3i chunk
) -> tile_coord {
    return tile_of_column({chunk.x, chunk.z});
}

[[nodiscard]] constexpr auto inside_world_height(
    int32 chunk_y
) -> bool {
    return chunk_y >= world_chunk_min_y && chunk_y <= world_chunk_max_y;
}

[[nodiscard]] constexpr auto chunk_slot(
    vec3i chunk
) -> std::optional<uint16> {
    if (!inside_world_height(chunk.y)) {
        return std::nullopt;
    }
    const auto tile = tile_of_chunk(chunk);
    const int32 lx  = chunk.x - (tile.x * tile_chunks);
    const int32 lz  = chunk.z - (tile.y * tile_chunks);
    const int32 ly  = chunk.y - world_chunk_min_y;
    return static_cast<uint16>(lx + (lz * tile_chunks) + (ly * tile_chunks * tile_chunks));
}

[[nodiscard]] constexpr auto chunk_of_slot(
    tile_coord tile, uint16 slot
) -> vec3i {
    const int32 lx = slot % tile_chunks;
    const int32 lz = (slot / tile_chunks) % tile_chunks;
    const int32 ly = slot / (tile_chunks * tile_chunks);
    return {(tile.x * tile_chunks) + lx, ly + world_chunk_min_y, (tile.y * tile_chunks) + lz};
}

[[nodiscard]] constexpr auto section_tag(
    std::string_view name
) -> uint32 {
    return static_cast<uint32>(static_cast<uint8>(name[0])) |
        (static_cast<uint32>(static_cast<uint8>(name[1])) << 8U) |
        (static_cast<uint32>(static_cast<uint8>(name[2])) << 16U) |
        (static_cast<uint32>(static_cast<uint8>(name[3])) << 24U);
}

enum class tile_section : uint32 {
    catalogs = section_tag("CATS"),
    chunks   = section_tag("CHNK"),
    summary  = section_tag("SUMM"),
    regions  = section_tag("REGN"),
};

enum class chunk_section : uint32 {
    voxels   = section_tag("VOXL"),
    sky      = section_tag("SKY_"),
    cover    = section_tag("COVR"),
    fixtures = section_tag("FIXT"),
    liquid   = section_tag("LIQD"),
    activity = section_tag("ACTV"),
};

enum class store_error : uint8 {
    io,
    malformed,
    foreign_version,
    incompatible_catalog,
    compression,
    outside_world,
    missing_world,
    foreign_world,
};

[[nodiscard]] auto describe(store_error error) -> std::string_view;

struct fixture_block {
    std::string tag{};
    uint16 version = 1;
    std::vector<uint8> bytes{};

    auto operator==(const fixture_block&) const -> bool = default;
};

struct fixture_record {
    std::string kind{};
    vec3i cell{};
    uint8 rotation = 0;
    uint8 variant  = 0;
    std::vector<fixture_block> blocks{};

    auto operator==(const fixture_record&) const -> bool = default;
};

struct catalog_entry {
    std::string name{};
    catalog_version version{};

    auto operator==(const catalog_entry&) const -> bool = default;
};

}  // namespace vw::content
