module vw.world.content;

import std;
import vw.core;
import :storage.bytes;

namespace vw::content {

namespace {

constexpr uint8 absent_sky = 0xFF;

auto put_catalogs(
    detail::byte_writer& out, std::span<const catalog_entry> catalogs
) -> void {
    const auto at = out.open_section(static_cast<uint32>(tile_section::catalogs));
    out.put_u16(static_cast<uint16>(catalogs.size()));
    for (const auto& entry : catalogs) {
        out.put_string(entry.name);
        out.put_u16(entry.version.major);
        out.put_u16(entry.version.minor);
    }
    out.close_section(at);
}

auto read_catalogs(
    std::span<const uint8> bytes
) -> std::optional<std::vector<catalog_entry>> {
    detail::byte_reader in{bytes};
    const uint16 count = in.u16();
    std::vector<catalog_entry> catalogs;
    for (uint16 i = 0; i < count && !in.failed(); ++i) {
        catalog_entry entry;
        entry.name          = in.string();
        entry.version.major = in.u16();
        entry.version.minor = in.u16();
        catalogs.push_back(std::move(entry));
    }
    if (in.failed() || !in.done()) {
        return std::nullopt;
    }
    return catalogs;
}

auto put_level(
    detail::byte_writer& out, int32 level
) -> void {
    out.put_u8(static_cast<uint8>(level - world_chunk_min_y));
}

auto read_level(
    detail::byte_reader& in
) -> int32 {
    return static_cast<int32>(in.u8()) + world_chunk_min_y;
}

auto put_columns(
    detail::byte_writer& out, std::span<const stored_column> columns
) -> void {
    const auto at = out.open_section(static_cast<uint32>(tile_section::columns));
    for (const auto& column : columns) {
        out.put_u32(column.pages.first);
        out.put_u32(column.pages.count);
        out.put_u32(column.bytes);
        out.put_u64(column.checksum);
        out.put_u8(static_cast<uint8>(column.frames.size()));
        out.put_u8(static_cast<uint8>(column.uniform.size()));
        for (const auto& frame : column.frames) {
            put_level(out, frame.level);
            out.put_u32(frame.size);
        }
        for (const auto& run : column.uniform) {
            put_level(out, run.low);
            put_level(out, run.high);
            out.put_u8(run.value.value.color.value);
            out.put_u8(run.value.value.material.value);
            out.put_u8(run.value.state.bits);
            out.put_u8(run.value.sky.value_or(absent_sky));
        }
    }
    out.close_section(at);
}

auto read_column(
    detail::byte_reader& in
) -> std::optional<stored_column> {
    stored_column column;
    column.pages.first       = in.u32();
    column.pages.count       = in.u32();
    column.bytes             = in.u32();
    column.checksum          = in.u64();
    const uint8 frame_count  = in.u8();
    const uint8 uniform_runs = in.u8();
    level_set taken;
    const auto take = [&](int32 level) {
        const bool fresh = inside_world_height(level) && !taken.has(level);
        taken.set(level);
        return fresh;
    };
    uint64 offset = 0;
    for (uint8 i = 0; i < frame_count; ++i) {
        stored_frame frame{.level = read_level(in), .offset = static_cast<uint32>(offset)};
        frame.size = in.u32();
        offset += frame.size;
        const bool ordered = i == 0 || column.frames.back().level > frame.level;
        if (in.failed() || !take(frame.level) || !ordered || frame.size == 0 ||
            offset > column.bytes) {
            return std::nullopt;
        }
        column.frames.push_back(frame);
    }
    for (uint8 i = 0; i < uniform_runs; ++i) {
        uniform_run run{.low = read_level(in), .high = read_level(in)};
        run.value.value    = voxel{color_id{in.u8()}, material_id{in.u8()}};
        run.value.state    = voxel_state{in.u8()};
        const uint8 sky    = in.u8();
        run.value.sky      = sky == absent_sky ? std::nullopt : std::optional{sky};
        const bool ordered = i == 0 || column.uniform.back().high < run.low;
        if (in.failed() || run.low > run.high || !ordered || !inside_world_height(run.high)) {
            return std::nullopt;
        }
        for (int32 level = run.low; level <= run.high; ++level) {
            if (!take(level)) {
                return std::nullopt;
            }
        }
        column.uniform.push_back(run);
    }
    const uint64 room = uint64{column.pages.count} * tile_page_size;
    if (in.failed() || offset != column.bytes || column.bytes > room ||
        (column.pages.count != 0 && column.pages.first < tile_head_pages)) {
        return std::nullopt;
    }
    return column;
}

auto put_regions(
    detail::byte_writer& out, const region_raster& regions
) -> void {
    const auto at = out.open_section(static_cast<uint32>(tile_section::regions));
    out.put_u16(static_cast<uint16>(region_raster_side));
    for (const region_id id : regions.cells) {
        out.put_u16(id);
    }
    out.close_section(at);
}

auto read_regions(
    std::span<const uint8> bytes
) -> std::optional<region_raster> {
    detail::byte_reader in{bytes};
    if (in.u16() != static_cast<uint16>(region_raster_side) || in.failed()) {
        return std::nullopt;
    }
    region_raster regions;
    for (auto& id : regions.cells) {
        id = in.u16();
    }
    if (in.failed() || !in.done()) {
        return std::nullopt;
    }
    return regions;
}

}  // namespace

auto stored_column::find_frame(
    int32 level
) const -> const stored_frame* {
    const auto found = std::ranges::find(frames, level, &stored_frame::level);
    return found != frames.end() ? &*found : nullptr;
}

auto stored_column::find_uniform(
    int32 level
) const -> const uniform_chunk* {
    const auto found = std::ranges::find_if(uniform, [&](const uniform_run& run) {
        return run.low <= level && level <= run.high;
    });
    return found != uniform.end() ? &found->value : nullptr;
}

auto stored_column::levels() const -> level_set {
    level_set held;
    for (const auto& frame : frames) {
        held.set(frame.level);
    }
    for (const auto& run : uniform) {
        for (int32 level = run.low; level <= run.high; ++level) {
            held.set(level);
        }
    }
    return held;
}

auto tile_index::column_of(
    uint16 slot
) const -> const stored_column& {
    return columns[static_cast<std::size_t>(slot % (tile_chunks * tile_chunks))];
}

auto tile_index::holds(
    uint16 slot
) const -> bool {
    const auto& column = column_of(slot);
    const int32 level  = tile_directory::level_of(slot);
    return column.find_frame(level) != nullptr || column.find_uniform(level) != nullptr;
}

auto tile_index::directory() const -> tile_directory {
    tile_directory known;
    for (uint16 at = 0; at < static_cast<uint16>(columns.size()); ++at) {
        auto& column = known.column_of(at);
        for (const auto& frame : columns[at].frames) {
            column.set_data(frame.level);
        }
        for (const auto& run : columns[at].uniform) {
            const bool plain = run.value.state == voxel_state{} && run.value.sky == uint8{0};
            for (int32 level = run.low; level <= run.high; ++level) {
                if (!plain) {
                    column.set_data(level);
                } else if (run.value.value.is_empty()) {
                    column.set_dark(level);
                } else {
                    column.set_stone(level, run.value.value);
                }
            }
        }
    }
    return known;
}

auto tile_index::chunk_count() const -> uint32 {
    return std::ranges::fold_left(columns, uint32{0}, [](uint32 total, const stored_column& at) {
        return total + static_cast<uint32>(at.levels().count());
    });
}

auto tile_index::stored_bytes() const -> uint64 {
    return std::ranges::fold_left(columns, uint64{0}, [](uint64 total, const stored_column& at) {
        return total + at.bytes;
    });
}

auto write_tile_root(
    const tile_root& root
) -> std::vector<uint8> {
    detail::byte_writer out;
    out.put_bytes(tile_magic);
    out.put_u16(tile_format_current.major);
    out.put_u16(tile_format_current.minor);
    out.put_i32(root.coord.x);
    out.put_i32(root.coord.y);
    out.put_u64(root.generation);
    out.put_u32(root.index.first);
    out.put_u32(root.index.count);
    out.put_u32(root.index_bytes);
    out.put_u64(root.index_checksum);
    auto bytes         = std::move(out).take();
    const uint64 check = detail::checksum_of(bytes);
    for (uint32 i = 0; i < 8; ++i) {
        bytes.push_back(static_cast<uint8>(check >> (i * 8U)));
    }
    return bytes;
}

auto read_tile_root(
    std::span<const uint8> page
) -> std::expected<tile_root, store_error> {
    detail::byte_reader in{page};
    const auto magic = in.bytes(tile_magic.size());
    if (in.failed() || !std::ranges::equal(magic, tile_magic)) {
        return std::unexpected(store_error::malformed);
    }
    const uint16 major = in.u16();
    static_cast<void>(in.u16());
    if (in.failed()) {
        return std::unexpected(store_error::malformed);
    }
    if (major != tile_format_current.major) {
        return std::unexpected(store_error::foreign_version);
    }
    tile_root root;
    root.coord.x          = in.i32();
    root.coord.y          = in.i32();
    root.generation       = in.u64();
    root.index.first      = in.u32();
    root.index.count      = in.u32();
    root.index_bytes      = in.u32();
    root.index_checksum   = in.u64();
    const auto covered    = page.size() - in.remaining();
    const uint64 expected = in.u64();
    if (in.failed() || detail::checksum_of(page.first(covered)) != expected ||
        root.generation == 0 || root.index.first < tile_head_pages ||
        root.index_bytes > uint64{root.index.count} * tile_page_size) {
        return std::unexpected(store_error::malformed);
    }
    return root;
}

auto write_tile_index(
    const tile_index& index
) -> std::vector<uint8> {
    detail::byte_writer out;
    put_catalogs(out, index.catalogs);
    put_columns(out, index.columns);
    if (index.regions) {
        put_regions(out, *index.regions);
    }
    for (const auto& section : index.other_sections) {
        const auto at = out.open_section(section.tag);
        out.put_bytes(section.bytes);
        out.close_section(at);
    }
    return std::move(out).take();
}

auto read_tile_index(
    const tile_root& root, std::span<const uint8> bytes
) -> std::expected<tile_index, store_error> {
    if (detail::checksum_of(bytes) != root.index_checksum) {
        return std::unexpected(store_error::malformed);
    }
    tile_index index{.coord = root.coord, .generation = root.generation, .pages = root.index};
    detail::byte_reader in{bytes};
    bool has_columns = false;
    while (!in.done()) {
        const uint32 tag   = in.u32();
        const uint32 size  = in.u32();
        const auto payload = in.bytes(size);
        if (in.failed()) {
            return std::unexpected(store_error::malformed);
        }
        switch (static_cast<tile_section>(tag)) {
            case tile_section::catalogs: {
                auto catalogs = read_catalogs(payload);
                if (!catalogs) {
                    return std::unexpected(store_error::malformed);
                }
                index.catalogs = std::move(*catalogs);
                break;
            }
            case tile_section::columns: {
                detail::byte_reader columns{payload};
                for (auto& column : index.columns) {
                    auto read = read_column(columns);
                    if (!read) {
                        return std::unexpected(store_error::malformed);
                    }
                    column = std::move(*read);
                }
                if (!columns.done()) {
                    return std::unexpected(store_error::malformed);
                }
                has_columns = true;
                break;
            }
            case tile_section::regions: {
                auto regions = read_regions(payload);
                if (!regions) {
                    return std::unexpected(store_error::malformed);
                }
                index.regions = *regions;
                break;
            }
            default:
                index.other_sections.push_back(
                    {.tag = tag, .bytes = std::vector<uint8>{payload.begin(), payload.end()}}
                );
                break;
        }
    }
    if (!has_columns) {
        return std::unexpected(store_error::malformed);
    }
    return index;
}

auto describe(
    store_error error
) -> std::string_view {
    switch (error) {
        case store_error::io:
            return "world storage input or output failed";
        case store_error::malformed:
            return "world storage data is malformed";
        case store_error::foreign_version:
            return "world storage uses another format major version";
        case store_error::incompatible_catalog:
            return "world storage uses an incompatible catalog version";
        case store_error::compression:
            return "world storage compression failed";
        case store_error::outside_world:
            return "chunk is outside the world";
        case store_error::missing_world:
            return "world directory has no world.json";
        case store_error::foreign_world:
            return "world.json describes another world";
    }
    return "unknown world storage error";
}

}  // namespace vw::content
