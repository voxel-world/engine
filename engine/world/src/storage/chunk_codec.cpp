module vw.world.content;

import std;
import vw.core;
import :storage.bytes;

namespace vw::content {

namespace {

constexpr int32 chunk_side   = light_field::side;
constexpr int32 chunk_pages  = light_field::pages_side;
constexpr uint8 page_uniform = 0;
constexpr uint8 page_coded   = 1;
constexpr uint8 page_raw     = 2;

template <typename T>
auto put_channel(
    detail::byte_writer& out, voxel_channel_view<T> channel
) -> void {
    if (channel.is_uniform()) {
        out.put_u8(page_uniform);
        out.put_u8(std::bit_cast<uint8>(channel.uniform));
        return;
    }
    page_dictionary<T> scratch;
    const page_dictionary<T>* coded = channel.coded;
    if (coded == nullptr &&
        page_dictionary<T>::encode(
            std::span<const T, voxel_page_volume>{channel.dense.data(), voxel_page_volume}, scratch
        )) {
        coded = &scratch;
    }
    if (coded != nullptr) {
        out.put_u8(page_coded);
        out.put_u8(coded->count);
        out.put_cells(std::span<const T>{coded->values.data(), coded->count});
        out.put_bytes(coded->codes);
        return;
    }
    out.put_u8(page_raw);
    out.put_cells(channel.dense);
}

template <typename T>
struct channel_buffer {
    T uniform{};
    page_dictionary<T> coded{};
    std::array<T, voxel_page_volume> dense{};
    uint8 mode = page_uniform;

    [[nodiscard]] auto view() const -> voxel_channel_view<T> {
        switch (mode) {
            case page_coded:
                return {{}, {}, &coded};
            case page_raw:
                return {{}, dense};
            default:
                return {uniform, {}};
        }
    }
};

template <typename T>
auto read_channel(
    detail::byte_reader& in, channel_buffer<T>& out
) -> bool {
    out.mode = in.u8();
    switch (out.mode) {
        case page_uniform:
            out.uniform = std::bit_cast<T>(in.u8());
            return !in.failed();
        case page_coded: {
            const uint8 count = in.u8();
            if (count == 0 || count > page_dictionary_capacity) {
                return false;
            }
            out.coded       = {};
            out.coded.count = count;
            in.cells(std::span<T>{out.coded.values.data(), count});
            in.cells(std::span<uint8>{out.coded.codes});
            if (in.failed()) {
                return false;
            }
            for (const uint8 pair : out.coded.codes) {
                if ((pair & 15U) >= count || (pair >> 4U) >= count) {
                    return false;
                }
            }
            return true;
        }
        case page_raw:
            in.cells(std::span<T>{out.dense});
            return !in.failed();
        default:
            return false;
    }
}

auto put_voxels(
    detail::byte_writer& out, model_view voxels
) -> void {
    const auto at = out.open_section(static_cast<uint32>(chunk_section::voxels));
    for (int32 z = 0; z < chunk_pages; ++z) {
        for (int32 y = 0; y < chunk_pages; ++y) {
            for (int32 x = 0; x < chunk_pages; ++x) {
                const auto page = voxels.page_at({x, y, z});
                put_channel(out, page.colors);
                put_channel(out, page.materials);
                put_channel(out, page.states);
            }
        }
    }
    out.close_section(at);
}

auto read_voxels(
    std::span<const uint8> bytes, model_draft& voxels
) -> bool {
    detail::byte_reader in{bytes};
    channel_buffer<color_id> colors;
    channel_buffer<material_id> materials;
    channel_buffer<voxel_state> states;
    for (int32 z = 0; z < chunk_pages; ++z) {
        for (int32 y = 0; y < chunk_pages; ++y) {
            for (int32 x = 0; x < chunk_pages; ++x) {
                if (!read_channel(in, colors) || !read_channel(in, materials) ||
                    !read_channel(in, states)) {
                    return false;
                }
                const model_page_view page{
                    .extent    = vec3i{voxel_page_size},
                    .colors    = colors.view(),
                    .materials = materials.view(),
                    .states    = states.view(),
                };
                if (!voxels.set_page({x, y, z}, page)) {
                    return false;
                }
            }
        }
    }
    return in.done();
}

auto put_sky(
    detail::byte_writer& out, const light_field& sky
) -> void {
    const auto at = out.open_section(static_cast<uint32>(chunk_section::sky));
    if (sky.is_uniform()) {
        out.put_u8(page_uniform);
        out.put_u8(sky.uniform_level());
        out.close_section(at);
        return;
    }
    out.put_u8(page_raw);
    for (int32 page = 0; page < light_field::page_count; ++page) {
        const uint16 entry = sky.page_entry(page);
        if (!light_field::is_mixed(entry)) {
            out.put_u8(page_uniform);
            out.put_u8(static_cast<uint8>(entry >> 1));
            continue;
        }
        const auto& cells = sky.mixed_page(entry);
        page_dictionary<uint8> coded;
        if (page_dictionary<uint8>::encode(cells, coded)) {
            out.put_u8(page_coded);
            out.put_u8(coded.count);
            out.put_bytes(std::span<const uint8>{coded.values.data(), coded.count});
            out.put_bytes(coded.codes);
        } else {
            out.put_u8(page_raw);
            out.put_bytes(cells);
        }
    }
    out.close_section(at);
}

auto read_sky(
    std::span<const uint8> bytes
) -> std::optional<light_field> {
    detail::byte_reader in{bytes};
    const uint8 layout = in.u8();
    if (layout == page_uniform) {
        const uint8 level = in.u8();
        if (in.failed() || !in.done() || level > light_field::max_level) {
            return std::nullopt;
        }
        return light_field{level};
    }
    if (layout != page_raw) {
        return std::nullopt;
    }
    std::vector<uint16> table(light_field::page_count);
    std::vector<light_field::page_type> pages;
    channel_buffer<uint8> page;
    for (int32 index = 0; index < light_field::page_count; ++index) {
        if (!read_channel(in, page)) {
            return std::nullopt;
        }
        if (page.mode == page_uniform) {
            if (page.uniform > light_field::max_level) {
                return std::nullopt;
            }
            table[static_cast<std::size_t>(index)] = static_cast<uint16>(page.uniform << 1);
            continue;
        }
        light_field::page_type cells{};
        if (page.mode == page_coded) {
            page.coded.expand(cells);
        } else {
            cells = page.dense;
        }
        if (std::ranges::any_of(cells, [](uint8 level) {
                return level > light_field::max_level;
            })) {
            return std::nullopt;
        }
        table[static_cast<std::size_t>(index)] = static_cast<uint16>(1U | (pages.size() << 1));
        pages.push_back(cells);
    }
    if (!in.done()) {
        return std::nullopt;
    }
    return light_field{std::move(table), std::move(pages)};
}

auto put_cover(
    detail::byte_writer& out, const cover_layer& cover
) -> void {
    const auto at = out.open_section(static_cast<uint32>(chunk_section::cover));
    out.put_u32(cover.size());
    cover.for_each([&](const cover_layer::entry& entry) {
        out.put_u8(static_cast<uint8>(entry.support.x));
        out.put_u8(static_cast<uint8>(entry.support.y));
        out.put_u8(static_cast<uint8>(entry.support.z));
        out.put_u8(entry.form);
    });
    out.close_section(at);
}

auto read_cover(
    std::span<const uint8> bytes
) -> std::optional<cover_layer> {
    detail::byte_reader in{bytes};
    const uint32 count = in.u32();
    if (in.failed() || in.remaining() != static_cast<std::size_t>(count) * 4U) {
        return std::nullopt;
    }
    std::vector<cover_layer::entry> entries;
    entries.reserve(count);
    for (uint32 i = 0; i < count; ++i) {
        cover_layer::entry entry;
        entry.support.x = in.u8();
        entry.support.y = in.u8();
        entry.support.z = in.u8();
        entry.form      = in.u8();
        if (entry.support.x >= chunk_side || entry.support.y >= chunk_side ||
            entry.support.z >= chunk_side || entry.form == 0) {
            return std::nullopt;
        }
        entries.push_back(entry);
    }
    return cover_layer{entries};
}

auto put_fixtures(
    detail::byte_writer& out, std::span<const fixture_record> fixtures
) -> void {
    const auto at = out.open_section(static_cast<uint32>(chunk_section::fixtures));
    std::vector<std::string_view> names;
    const auto name_index = [&](std::string_view name) -> uint16 {
        const auto found = std::ranges::find(names, name);
        if (found != names.end()) {
            return static_cast<uint16>(found - names.begin());
        }
        names.push_back(name);
        return static_cast<uint16>(names.size() - 1);
    };
    for (const auto& record : fixtures) {
        static_cast<void>(name_index(record.kind));
        for (const auto& block : record.blocks) {
            static_cast<void>(name_index(block.tag));
        }
    }
    out.put_u16(static_cast<uint16>(names.size()));
    for (const auto name : names) {
        out.put_string(name);
    }
    out.put_u32(static_cast<uint32>(fixtures.size()));
    for (const auto& record : fixtures) {
        out.put_u16(name_index(record.kind));
        out.put_u8(static_cast<uint8>(record.cell.x));
        out.put_u8(static_cast<uint8>(record.cell.y));
        out.put_u8(static_cast<uint8>(record.cell.z));
        out.put_u8(record.rotation);
        out.put_u8(record.variant);
        out.put_u16(static_cast<uint16>(record.blocks.size()));
        for (const auto& block : record.blocks) {
            out.put_u16(name_index(block.tag));
            out.put_u16(block.version);
            out.put_u32(static_cast<uint32>(block.bytes.size()));
            out.put_bytes(block.bytes);
        }
    }
    out.close_section(at);
}

auto read_fixtures(
    std::span<const uint8> bytes
) -> std::optional<std::vector<fixture_record>> {
    detail::byte_reader in{bytes};
    const uint16 name_count = in.u16();
    std::vector<std::string> names;
    names.reserve(name_count);
    for (uint16 i = 0; i < name_count && !in.failed(); ++i) {
        names.push_back(in.string());
    }
    const uint32 count = in.u32();
    if (in.failed() || count > in.remaining()) {
        return std::nullopt;
    }
    const auto name_at = [&](uint16 index) -> std::optional<std::string> {
        if (index >= names.size()) {
            return std::nullopt;
        }
        return names[index];
    };
    std::vector<fixture_record> records;
    records.reserve(count);
    for (uint32 i = 0; i < count; ++i) {
        fixture_record record;
        const auto kind     = name_at(in.u16());
        record.cell.x       = in.u8();
        record.cell.y       = in.u8();
        record.cell.z       = in.u8();
        record.rotation     = in.u8();
        record.variant      = in.u8();
        const uint16 blocks = in.u16();
        if (in.failed() || !kind || record.cell.x >= chunk_side || record.cell.y >= chunk_side ||
            record.cell.z >= chunk_side || record.rotation > 3) {
            return std::nullopt;
        }
        record.kind = *kind;
        record.blocks.reserve(blocks);
        for (uint16 b = 0; b < blocks; ++b) {
            fixture_block block;
            const auto tag    = name_at(in.u16());
            block.version     = in.u16();
            const uint32 size = in.u32();
            const auto taken  = in.bytes(size);
            if (in.failed() || !tag) {
                return std::nullopt;
            }
            block.tag = *tag;
            block.bytes.assign(taken.begin(), taken.end());
            record.blocks.push_back(std::move(block));
        }
        records.push_back(std::move(record));
    }
    if (!in.done()) {
        return std::nullopt;
    }
    return records;
}

auto uniform_of(
    const chunk_source& source
) -> std::optional<uniform_chunk> {
    if ((source.cover != nullptr && !source.cover->empty()) || !source.fixtures.empty()) {
        return std::nullopt;
    }
    if (source.sky != nullptr && !source.sky->is_uniform()) {
        return std::nullopt;
    }
    std::optional<uniform_chunk> held;
    for (int32 z = 0; z < chunk_pages; ++z) {
        for (int32 y = 0; y < chunk_pages; ++y) {
            for (int32 x = 0; x < chunk_pages; ++x) {
                const auto page = source.voxels.page_at({x, y, z});
                if (!page.colors.is_uniform() || !page.materials.is_uniform() ||
                    !page.states.is_uniform()) {
                    return std::nullopt;
                }
                const uniform_chunk here{
                    .value = voxel{page.colors.uniform, page.materials.uniform},
                    .state = page.states.uniform,
                    .sky   = source.sky != nullptr ?
                          std::optional{source.sky->uniform_level()} :
                          std::nullopt,
                };
                if (held && *held != here) {
                    return std::nullopt;
                }
                held = here;
            }
        }
    }
    return held;
}

}  // namespace

auto encode_chunk(
    const chunk_source& source
) -> std::expected<encoded_chunk, store_error> {
    if (!source.voxels.valid() || source.voxels.size() != vec3i{chunk_side}) {
        return std::unexpected(store_error::malformed);
    }
    if (const auto uniform = uniform_of(source)) {
        return encoded_chunk{.kind = stored_chunk_kind::uniform, .uniform = *uniform, .frame = {}};
    }
    detail::byte_writer out;
    put_voxels(out, source.voxels);
    if (source.sky != nullptr) {
        put_sky(out, *source.sky);
    }
    if (source.cover != nullptr && !source.cover->empty()) {
        put_cover(out, *source.cover);
    }
    if (!source.fixtures.empty()) {
        put_fixtures(out, source.fixtures);
    }
    const auto plain = std::move(out).take();
    auto packed      = compress::compress_bytes(plain, source.compression_level);
    if (!packed) {
        return std::unexpected(store_error::compression);
    }
    return encoded_chunk{
        .kind = stored_chunk_kind::data, .uniform = {}, .frame = std::move(*packed)
    };
}

auto decode_chunk(
    const encoded_chunk& source, int32 world_units_per_voxel
) -> std::expected<decoded_chunk, store_error> {
    auto voxels = model_draft::create(vec3i{chunk_side}, world_units_per_voxel);
    if (!voxels) {
        return std::unexpected(store_error::malformed);
    }
    if (source.kind == stored_chunk_kind::uniform) {
        if (!voxels->fill(source.uniform.value)) {
            return std::unexpected(store_error::malformed);
        }
        if (source.uniform.state != voxel_state{} && !source.uniform.value.color.is_empty()) {
            for (int32 z = 0; z < chunk_pages; ++z) {
                for (int32 y = 0; y < chunk_pages; ++y) {
                    for (int32 x = 0; x < chunk_pages; ++x) {
                        const model_page_view page{
                            .extent    = vec3i{voxel_page_size},
                            .colors    = {source.uniform.value.color, {}},
                            .materials = {source.uniform.value.material, {}},
                            .states    = {source.uniform.state, {}},
                        };
                        static_cast<void>(voxels->set_page({x, y, z}, page));
                    }
                }
            }
        }
        decoded_chunk result{.voxels = std::move(*voxels), .sky = {}, .cover = {}, .fixtures = {}};
        if (source.uniform.sky) {
            if (*source.uniform.sky > light_field::max_level) {
                return std::unexpected(store_error::malformed);
            }
            result.sky = light_field{*source.uniform.sky};
        }
        return result;
    }
    if (source.kind != stored_chunk_kind::data) {
        return std::unexpected(store_error::malformed);
    }
    auto plain = compress::decompress_bytes(source.frame, chunk_frame_limit);
    if (!plain) {
        return std::unexpected(store_error::compression);
    }
    decoded_chunk result{.voxels = std::move(*voxels), .sky = {}, .cover = {}, .fixtures = {}};
    bool has_voxels = false;
    detail::byte_reader in{*plain};
    while (!in.done()) {
        const uint32 tag   = in.u32();
        const uint32 size  = in.u32();
        const auto payload = in.bytes(size);
        if (in.failed()) {
            return std::unexpected(store_error::malformed);
        }
        switch (static_cast<chunk_section>(tag)) {
            case chunk_section::voxels:
                if (!read_voxels(payload, result.voxels)) {
                    return std::unexpected(store_error::malformed);
                }
                has_voxels = true;
                break;
            case chunk_section::sky: {
                auto sky = read_sky(payload);
                if (!sky) {
                    return std::unexpected(store_error::malformed);
                }
                result.sky = std::move(*sky);
                break;
            }
            case chunk_section::cover: {
                auto cover = read_cover(payload);
                if (!cover) {
                    return std::unexpected(store_error::malformed);
                }
                result.cover = std::move(*cover);
                break;
            }
            case chunk_section::fixtures: {
                auto fixtures = read_fixtures(payload);
                if (!fixtures) {
                    return std::unexpected(store_error::malformed);
                }
                result.fixtures = std::move(*fixtures);
                break;
            }
            default:
                break;
        }
    }
    if (!has_voxels) {
        return std::unexpected(store_error::malformed);
    }
    return result;
}

}  // namespace vw::content
