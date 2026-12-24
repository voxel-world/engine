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

inline constexpr tile_format_version tile_format_current{2, 0};

inline constexpr int32 stored_chunk_side = 64;
inline constexpr int32 tile_side_voxels  = tile_chunks * stored_chunk_side;
inline constexpr int32 world_tiles_side  = 64;
inline constexpr int32 world_tile_min    = -(world_tiles_side / 2);
inline constexpr int32 world_tile_max    = (world_tiles_side / 2) - 1;

[[nodiscard]] constexpr auto tile_floor_div(
    int32 value, int32 divisor
) -> int32 {
    return value >= 0 ? value / divisor : ((value + 1) / divisor) - 1;
}

[[nodiscard]] constexpr auto inside_world_tiles(
    vec2i tile
) -> bool {
    return tile.x >= world_tile_min && tile.x <= world_tile_max && tile.y >= world_tile_min &&
        tile.y <= world_tile_max;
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

[[nodiscard]] constexpr auto inside_world_columns(
    vec2i column
) -> bool {
    return inside_world_tiles(tile_of_column(column));
}

[[nodiscard]] constexpr auto inside_world(
    vec3i chunk
) -> bool {
    return inside_world_height(chunk.y) && inside_world_tiles(tile_of_chunk(chunk));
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

using region_id = uint16;

inline constexpr region_id void_region     = 0;
inline constexpr int32 region_cell_voxels  = 16;
inline constexpr int32 region_raster_side  = tile_side_voxels / region_cell_voxels;
inline constexpr int32 region_raster_cells = region_raster_side * region_raster_side;

struct region_raster {
    std::array<region_id, region_raster_cells> cells{};

    [[nodiscard]] constexpr auto at(
        int32 x, int32 z
    ) const -> region_id {
        return cells[static_cast<std::size_t>((z * region_raster_side) + x)];
    }

    constexpr auto set(
        int32 x, int32 z, region_id id
    ) -> void {
        cells[static_cast<std::size_t>((z * region_raster_side) + x)] = id;
    }

    auto operator==(const region_raster&) const -> bool = default;
};

class level_set {
public:
    [[nodiscard]] constexpr auto has(
        int32 chunk_y
    ) const -> bool {
        if (!inside_world_height(chunk_y)) {
            return false;
        }
        const uint32 bit = bit_of_(chunk_y);
        return ((words_[bit >> 6U] >> (bit & 63U)) & 1U) != 0U;
    }

    constexpr auto set(
        int32 chunk_y
    ) -> void {
        if (inside_world_height(chunk_y)) {
            const uint32 bit = bit_of_(chunk_y);
            words_[bit >> 6U] |= uint64{1} << (bit & 63U);
        }
    }

    constexpr auto clear(
        int32 chunk_y
    ) -> void {
        if (inside_world_height(chunk_y)) {
            const uint32 bit = bit_of_(chunk_y);
            words_[bit >> 6U] &= ~(uint64{1} << (bit & 63U));
        }
    }

    [[nodiscard]] constexpr auto any() const -> bool {
        return (words_[0] | words_[1]) != 0U;
    }

    [[nodiscard]] constexpr auto count() const -> int32 {
        return std::popcount(words_[0]) + std::popcount(words_[1]);
    }

    [[nodiscard]] constexpr auto lowest() const -> std::optional<int32> {
        if (words_[0] != 0U) {
            return world_chunk_min_y + std::countr_zero(words_[0]);
        }
        if (words_[1] != 0U) {
            return world_chunk_min_y + 64 + std::countr_zero(words_[1]);
        }
        return std::nullopt;
    }

    template <typename Visit>
    constexpr auto for_each(
        Visit&& visit
    ) const -> void {
        for (int32 half = 0; half < 2; ++half) {
            for (uint64 left = words_[static_cast<std::size_t>(half)]; left != 0U;
                 left &= left - 1U) {
                visit(world_chunk_min_y + (half * 64) + std::countr_zero(left));
            }
        }
    }

    [[nodiscard]] constexpr auto raised() const -> level_set {
        return level_set{words_[0] << 1U, (words_[1] << 1U) | (words_[0] >> 63U)};
    }

    [[nodiscard]] constexpr auto lowered() const -> level_set {
        return level_set{(words_[0] >> 1U) | (words_[1] << 63U), words_[1] >> 1U};
    }

    [[nodiscard]] constexpr auto operator~() const -> level_set {
        return level_set{~words_[0], ~words_[1]};
    }

    [[nodiscard]] constexpr auto operator|(
        const level_set& other
    ) const -> level_set {
        return level_set{words_[0] | other.words_[0], words_[1] | other.words_[1]};
    }

    [[nodiscard]] constexpr auto operator&(
        const level_set& other
    ) const -> level_set {
        return level_set{words_[0] & other.words_[0], words_[1] & other.words_[1]};
    }

    constexpr level_set() = default;

    auto operator==(const level_set&) const -> bool = default;

private:
    constexpr level_set(
        uint64 low, uint64 high
    )
        : words_{low, high} {}

    [[nodiscard]] static constexpr auto bit_of_(
        int32 chunk_y
    ) -> uint32 {
        return static_cast<uint32>(chunk_y - world_chunk_min_y);
    }

    static_assert(world_chunk_levels == 128);
    std::array<uint64, 2> words_{};
};

struct stone_run {
    int32 low  = 0;
    int32 high = 0;
    voxel value{};

    auto operator==(const stone_run&) const -> bool = default;
};

// см. docs/architecture/world.md#вид-чанка
class column_record {
public:
    [[nodiscard]] auto data() const -> const level_set& {
        return data_;
    }

    [[nodiscard]] auto stone() const -> const level_set& {
        return stone_;
    }

    [[nodiscard]] auto air() const -> level_set {
        return ~(data_ | stone_);
    }

    [[nodiscard]] auto is_dark(
        int32 chunk_y
    ) const -> bool {
        return dark_.has(chunk_y);
    }

    [[nodiscard]] auto stone_at(int32 chunk_y) const -> voxel;

    auto set_data(int32 chunk_y) -> void;
    auto set_data(const level_set& levels) -> void;
    auto set_stone(int32 chunk_y, voxel value) -> void;
    auto set_dark(int32 chunk_y) -> void;
    auto set_air(int32 chunk_y) -> void;

    auto operator==(const column_record&) const -> bool = default;

private:
    level_set data_;
    level_set stone_;
    level_set dark_;
    std::vector<stone_run> runs_;
};

class tile_directory {
public:
    [[nodiscard]] auto column(
        int32 lx, int32 lz
    ) const -> const column_record& {
        return columns_[static_cast<std::size_t>((lz * tile_chunks) + lx)];
    }

    [[nodiscard]] auto column_of(
        uint16 slot
    ) -> column_record& {
        return columns_[static_cast<std::size_t>(slot % (tile_chunks * tile_chunks))];
    }

    [[nodiscard]] static constexpr auto level_of(
        uint16 slot
    ) -> int32 {
        return (slot / (tile_chunks * tile_chunks)) + world_chunk_min_y;
    }

    [[nodiscard]] auto at_chunk(
        vec3i chunk
    ) const -> const column_record& {
        const auto tile = tile_of_chunk(chunk);
        return column(chunk.x - (tile.x * tile_chunks), chunk.z - (tile.y * tile_chunks));
    }

    [[nodiscard]] auto data_count() const -> int32;
    [[nodiscard]] auto stone_count() const -> int32;

    auto operator==(const tile_directory&) const -> bool = default;

private:
    std::array<column_record, static_cast<std::size_t>(tile_chunks * tile_chunks)> columns_{};
};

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
    columns  = section_tag("COLS"),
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
