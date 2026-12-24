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

auto put_chunks(
    detail::byte_writer& out, std::span<const stored_slot> chunks
) -> void {
    const auto at = out.open_section(static_cast<uint32>(tile_section::chunks));
    out.put_u32(static_cast<uint32>(chunks.size()));
    for (const auto& stored : chunks) {
        const auto& chunk = stored.chunk;
        out.put_u16(stored.slot);
        out.put_u8(static_cast<uint8>(chunk.kind));
        out.put_u8(chunk.uniform.value.color.value);
        out.put_u8(chunk.uniform.value.material.value);
        out.put_u8(chunk.uniform.state.bits);
        out.put_u8(chunk.uniform.sky.value_or(absent_sky));
        out.put_u32(static_cast<uint32>(chunk.frame.size()));
    }
    for (const auto& stored : chunks) {
        out.put_bytes(stored.chunk.frame);
    }
    out.close_section(at);
}

auto read_chunks(
    std::span<const uint8> bytes
) -> std::optional<std::vector<stored_slot>> {
    detail::byte_reader in{bytes};
    const uint32 count = in.u32();
    if (in.failed() || count > static_cast<uint32>(tile_slot_count)) {
        return std::nullopt;
    }
    std::vector<stored_slot> chunks(count);
    std::vector<uint32> sizes(count);
    for (uint32 i = 0; i < count; ++i) {
        auto& stored               = chunks[i];
        stored.slot                = in.u16();
        stored.chunk.kind          = static_cast<stored_chunk_kind>(in.u8());
        stored.chunk.uniform.value = voxel{color_id{in.u8()}, material_id{in.u8()}};
        stored.chunk.uniform.state = voxel_state{in.u8()};
        const uint8 sky            = in.u8();
        stored.chunk.uniform.sky   = sky == absent_sky ? std::nullopt : std::optional{sky};
        sizes[i]                   = in.u32();
        const bool known_kind      = stored.chunk.kind == stored_chunk_kind::uniform ||
            stored.chunk.kind == stored_chunk_kind::data;
        const bool ordered = i == 0 || chunks[i - 1].slot < stored.slot;
        if (in.failed() || !known_kind || !ordered ||
            stored.slot >= static_cast<uint16>(tile_slot_count) ||
            (stored.chunk.kind == stored_chunk_kind::uniform && sizes[i] != 0)) {
            return std::nullopt;
        }
    }
    for (uint32 i = 0; i < count; ++i) {
        const auto frame = in.bytes(sizes[i]);
        if (in.failed()) {
            return std::nullopt;
        }
        chunks[i].chunk.frame.assign(frame.begin(), frame.end());
    }
    if (!in.done()) {
        return std::nullopt;
    }
    return chunks;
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

auto tile_image::directory() const -> tile_directory {
    tile_directory known;
    for (const auto& stored : chunks) {
        const auto& chunk = stored.chunk;
        auto& column      = known.column_of(stored.slot);
        const int32 level = tile_directory::level_of(stored.slot);
        const bool plain  = chunk.kind == stored_chunk_kind::uniform &&
            chunk.uniform.state == voxel_state{} && chunk.uniform.sky == uint8{0};
        if (!plain) {
            column.set_data(level);
        } else if (chunk.uniform.value.is_empty()) {
            column.set_dark(level);
        } else {
            column.set_stone(level, chunk.uniform.value);
        }
    }
    return known;
}

auto tile_image::find(
    uint16 slot
) const -> const stored_slot* {
    const auto found = std::ranges::lower_bound(chunks, slot, {}, &stored_slot::slot);
    return found != chunks.end() && found->slot == slot ? &*found : nullptr;
}

auto tile_image::put(
    uint16 slot, encoded_chunk chunk
) -> void {
    const auto found = std::ranges::lower_bound(chunks, slot, {}, &stored_slot::slot);
    if (found != chunks.end() && found->slot == slot) {
        found->chunk = std::move(chunk);
        return;
    }
    chunks.insert(found, stored_slot{.slot = slot, .chunk = std::move(chunk)});
}

auto tile_image::erase(
    uint16 slot
) -> void {
    const auto found = std::ranges::lower_bound(chunks, slot, {}, &stored_slot::slot);
    if (found != chunks.end() && found->slot == slot) {
        chunks.erase(found);
    }
}

auto tile_image::stored_bytes() const -> uint64 {
    uint64 total = 0;
    for (const auto& stored : chunks) {
        total += stored.chunk.frame.size();
    }
    return total;
}

auto write_tile_image(
    const tile_image& image
) -> std::vector<uint8> {
    detail::byte_writer out;
    out.put_bytes(tile_magic);
    out.put_u16(tile_format_current.major);
    out.put_u16(tile_format_current.minor);
    out.put_i32(image.coord.x);
    out.put_i32(image.coord.y);
    put_catalogs(out, image.catalogs);
    put_chunks(out, image.chunks);
    if (image.regions) {
        put_regions(out, *image.regions);
    }
    for (const auto& section : image.other_sections) {
        const auto at = out.open_section(section.tag);
        out.put_bytes(section.bytes);
        out.close_section(at);
    }
    return std::move(out).take();
}

auto read_tile_image(
    std::span<const uint8> bytes
) -> std::expected<tile_image, store_error> {
    detail::byte_reader in{bytes};
    const auto magic = in.bytes(tile_magic.size());
    if (in.failed() || !std::ranges::equal(magic, tile_magic)) {
        return std::unexpected(store_error::malformed);
    }
    tile_image image;
    image.version.major = in.u16();
    image.version.minor = in.u16();
    image.coord.x       = in.i32();
    image.coord.y       = in.i32();
    if (in.failed()) {
        return std::unexpected(store_error::malformed);
    }
    if (image.version.major != tile_format_current.major) {
        return std::unexpected(store_error::foreign_version);
    }
    bool has_chunks = false;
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
                image.catalogs = std::move(*catalogs);
                break;
            }
            case tile_section::chunks: {
                auto chunks = read_chunks(payload);
                if (!chunks) {
                    return std::unexpected(store_error::malformed);
                }
                image.chunks = std::move(*chunks);
                has_chunks   = true;
                break;
            }
            case tile_section::regions: {
                auto regions = read_regions(payload);
                if (!regions) {
                    return std::unexpected(store_error::malformed);
                }
                image.regions = *regions;
                break;
            }
            default:
                image.other_sections.push_back(
                    {.tag = tag, .bytes = std::vector<uint8>{payload.begin(), payload.end()}}
                );
                break;
        }
    }
    if (!has_chunks) {
        return std::unexpected(store_error::malformed);
    }
    return image;
}

}  // namespace vw::content

namespace vw::content {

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
