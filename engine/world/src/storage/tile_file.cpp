module vw.world.content;

import std;
import vw.core;
import :storage.bytes;

namespace vw::content {

namespace {

constexpr auto page_offset(
    uint32 page
) -> uint64 {
    return uint64{page} * tile_page_size;
}

constexpr auto pages_for(
    uint64 bytes
) -> uint32 {
    return static_cast<uint32>((bytes + tile_page_size - 1) / tile_page_size);
}

struct pending_write {
    page_run pages;
    std::vector<uint8> bytes;
};

auto write_runs(
    tile_device& device, std::vector<pending_write>& writes
) -> std::expected<uint64, store_error> {
    std::ranges::sort(writes, {}, [](const pending_write& at) { return at.pages.first; });
    uint64 written = 0;
    for (std::size_t from = 0; from < writes.size();) {
        auto joined = std::move(writes[from].bytes);
        joined.resize(uint64{writes[from].pages.count} * tile_page_size);
        std::size_t next = from + 1;
        for (; next < writes.size() && writes[next].pages.first == writes[next - 1].pages.end();
             ++next) {
            const auto at = joined.size();
            joined.resize(at + (uint64{writes[next].pages.count} * tile_page_size));
            std::ranges::copy(
                writes[next].bytes, joined.begin() + static_cast<std::ptrdiff_t>(at)
            );
        }
        if (auto done = device.write_at(page_offset(writes[from].pages.first), joined); !done) {
            return std::unexpected(done.error());
        }
        written += joined.size();
        from = next;
    }
    return written;
}

auto uniform_runs_of(
    const std::map<int32, uniform_chunk>& levels
) -> std::vector<uniform_run> {
    std::vector<uniform_run> runs;
    for (const auto& [level, value] : levels) {
        if (!runs.empty() && runs.back().high + 1 == level && runs.back().value == value) {
            runs.back().high = level;
        } else {
            runs.push_back({.low = level, .high = level, .value = value});
        }
    }
    return runs;
}

}  // namespace

memory_tile_device::memory_tile_device(
    std::vector<uint8> bytes
)
    : bytes_{std::move(bytes)} {}

auto memory_tile_device::size() const -> std::expected<uint64, store_error> {
    return bytes_.size();
}

auto memory_tile_device::read_at(
    uint64 offset, std::span<uint8> out
) const -> std::expected<void, store_error> {
    if (offset > bytes_.size() || bytes_.size() - offset < out.size()) {
        return std::unexpected(store_error::malformed);
    }
    std::ranges::copy(std::span{bytes_}.subspan(offset, out.size()), out.begin());
    return {};
}

auto memory_tile_device::write_at(
    uint64 offset, std::span<const uint8> bytes
) -> std::expected<void, store_error> {
    if (bytes_.size() < offset + bytes.size()) {
        bytes_.resize(offset + bytes.size());
    }
    std::ranges::copy(bytes, bytes_.begin() + static_cast<std::ptrdiff_t>(offset));
    return {};
}

auto memory_tile_device::flush() -> std::expected<void, store_error> {
    return {};
}

auto memory_tile_device::resize(
    uint64 size
) -> std::expected<void, store_error> {
    bytes_.resize(size);
    return {};
}

disk_tile_device::disk_tile_device(
    fs::random_file file
)
    : file_{std::move(file)} {}

auto disk_tile_device::size() const -> std::expected<uint64, store_error> {
    const auto size = file_.size();
    return size ? std::expected<uint64, store_error>{*size} : std::unexpected(store_error::io);
}

auto disk_tile_device::read_at(
    uint64 offset, std::span<uint8> out
) const -> std::expected<void, store_error> {
    const auto count = file_.read_at(offset, out);
    if (!count) {
        return std::unexpected(store_error::io);
    }
    if (*count != out.size()) {
        return std::unexpected(store_error::malformed);
    }
    return {};
}

auto disk_tile_device::write_at(
    uint64 offset, std::span<const uint8> bytes
) -> std::expected<void, store_error> {
    if (!file_.write_at(offset, bytes)) {
        return std::unexpected(store_error::io);
    }
    return {};
}

auto disk_tile_device::flush() -> std::expected<void, store_error> {
    if (!file_.flush()) {
        return std::unexpected(store_error::io);
    }
    return {};
}

auto disk_tile_device::resize(
    uint64 size
) -> std::expected<void, store_error> {
    if (!file_.resize(size)) {
        return std::unexpected(store_error::io);
    }
    return {};
}

column_data::column_data(
    stored_column layout, std::vector<uint8> bytes
)
    : layout_{std::move(layout)}, bytes_{std::move(bytes)} {}

auto column_data::find(
    int32 level
) const -> std::optional<encoded_chunk> {
    if (const auto* uniform = layout_.find_uniform(level)) {
        return encoded_chunk{
            .kind = stored_chunk_kind::uniform, .uniform = *uniform, .frame = {}
        };
    }
    if (const auto* frame = layout_.find_frame(level)) {
        const auto held = std::span{bytes_}.subspan(frame->offset, frame->size);
        return encoded_chunk{
            .kind    = stored_chunk_kind::data,
            .uniform = {},
            .frame   = std::vector<uint8>{held.begin(), held.end()},
        };
    }
    return std::nullopt;
}

auto column_data::top_bytes() const -> std::span<const uint8> {
    return std::span{bytes_}.first(layout_.top_bytes);
}

auto column_data::tops() const -> std::expected<top_map, store_error> {
    if (layout_.top_bytes != 0) {
        return decode_top_map(top_bytes());
    }
    auto levels = layout_.levels();
    top_map tops;
    auto voxels = std::make_unique<voxel_occupancy>();
    for (int32 level = world_chunk_max_y; level >= world_chunk_min_y && !tops.is_closed();
         --level) {
        if (!levels.has(level)) {
            continue;
        }
        const auto held = find(level);
        if (held->kind == stored_chunk_kind::uniform) {
            if (!held->uniform.value.is_empty()) {
                tops.cover_all(level);
            }
            continue;
        }
        const auto decoded = decode_chunk(*held, 1);
        if (!decoded) {
            return std::unexpected(decoded.error());
        }
        voxels->clear();
        if (build_x_rows(decoded->voxels.read(), *voxels)) {
            tops.cover(level, *voxels);
        }
    }
    return tops;
}

auto tile_change::put(
    uint16 slot, encoded_chunk chunk
) -> void {
    chunks_.insert_or_assign(slot, std::optional{std::move(chunk)});
}

auto tile_change::erase(
    uint16 slot
) -> void {
    chunks_.insert_or_assign(slot, std::nullopt);
}

auto tile_change::put_tops(
    int32 lx, int32 lz, std::vector<uint8> encoded
) -> void {
    tops_.insert_or_assign(
        static_cast<std::size_t>((lz * tile_chunks) + lx), std::move(encoded)
    );
}

auto tile_change::set_regions(
    std::optional<region_raster> regions
) -> void {
    regions_ = std::move(regions);
}

auto tile_change::put_section(
    raw_tile_section section
) -> void {
    sections_.push_back(std::move(section));
}

tile_file::tile_file(
    std::unique_ptr<tile_device> device, tile_coord tile
)
    : device_{std::move(device)}, tile_{tile} {}

auto tile_file::open(
    std::unique_ptr<tile_device> device, tile_coord tile
) -> std::expected<tile_file, store_error> {
    tile_file made{std::move(device), tile};
    const auto size = made.device_->size();
    if (!size) {
        return std::unexpected(size.error());
    }
    if (*size == 0) {
        return made;
    }
    std::array<std::expected<tile_root, store_error>, tile_head_pages> roots{
        std::unexpected(store_error::malformed), std::unexpected(store_error::malformed)
    };
    std::array<bool, tile_head_pages> blank{true, true};
    for (uint32 at = 0; at < tile_head_pages; ++at) {
        if (*size <= page_offset(at)) {
            continue;
        }
        std::vector<uint8> page(
            static_cast<std::size_t>(std::min<uint64>(tile_page_size, *size - page_offset(at)))
        );
        if (auto read = made.device_->read_at(page_offset(at), page); !read) {
            return std::unexpected(read.error());
        }
        blank[at] = std::ranges::all_of(page, [](uint8 byte) { return byte == 0; });
        roots[at] = read_tile_root(page);
        if (!roots[at] && roots[at].error() == store_error::foreign_version) {
            return std::unexpected(store_error::foreign_version);
        }
    }
    if (blank[0] && !roots[1]) {
        return made;
    }
    std::vector<tile_root> usable;
    for (const auto& root : roots) {
        if (root && root->coord == tile) {
            usable.push_back(*root);
        }
    }
    std::ranges::sort(usable, std::greater{}, &tile_root::generation);
    auto failure = store_error::malformed;
    for (const auto& root : usable) {
        const auto adopted = made.adopt_(root);
        if (adopted) {
            return made;
        }
        failure = adopted.error();
    }
    return std::unexpected(failure);
}

auto tile_file::adopt_(
    const tile_root& root
) -> std::expected<void, store_error> {
    const auto size = device_->size();
    if (!size) {
        return std::unexpected(size.error());
    }
    if (page_offset(root.index.first) + (uint64{root.index.count} * tile_page_size) > *size) {
        return std::unexpected(store_error::malformed);
    }
    std::vector<uint8> bytes(root.index_bytes);
    if (auto read = device_->read_at(page_offset(root.index.first), bytes); !read) {
        return std::unexpected(read.error());
    }
    auto index = read_tile_index(root, bytes);
    if (!index) {
        return std::unexpected(index.error());
    }
    std::vector<page_run> held{root.index};
    for (const auto& column : index->columns) {
        if (page_offset(column.pages.first) + (uint64{column.pages.count} * tile_page_size) >
            *size) {
            return std::unexpected(store_error::malformed);
        }
        held.push_back(column.pages);
    }
    page_allocator pages{tile_head_pages};
    std::ranges::sort(held, {}, &page_run::first);
    if (!std::ranges::all_of(held, [&](page_run run) { return pages.reserve(run); })) {
        return std::unexpected(store_error::malformed);
    }
    pages_ = std::move(pages);
    index_ = std::make_shared<const tile_index>(std::move(*index));
    return {};
}

auto tile_file::read_column_(
    const stored_column& column
) const -> std::expected<column_data, store_error> {
    std::vector<uint8> bytes(column.bytes);
    if (!bytes.empty()) {
        if (auto read = device_->read_at(page_offset(column.pages.first), bytes); !read) {
            return std::unexpected(read.error());
        }
        if (detail::checksum_of(bytes) != column.checksum) {
            return std::unexpected(store_error::malformed);
        }
    }
    return column_data{column, std::move(bytes)};
}

auto tile_file::read_column(
    int32 lx, int32 lz
) const -> std::expected<column_data, store_error> {
    if (!index_) {
        return column_data{{}, {}};
    }
    return read_column_(index_->columns[static_cast<std::size_t>((lz * tile_chunks) + lx)]);
}

auto tile_file::file_bytes() const -> uint64 {
    return index_ ? page_offset(pages_.end()) : 0;
}

auto tile_file::commit(
    const tile_change& change, std::vector<catalog_entry> catalogs
) -> std::expected<index_ptr, store_error> {
    if (broken_) {
        return std::unexpected(store_error::io);
    }
    tile_index next = index_ ? *index_ : tile_index{.coord = tile_};
    ++next.generation;
    next.catalogs = std::move(catalogs);
    if (change.regions_) {
        next.regions = *change.regions_;
    }
    for (const auto& section : change.sections_) {
        std::erase_if(next.other_sections, [&](const raw_tile_section& held) {
            return held.tag == section.tag;
        });
        next.other_sections.push_back(section);
    }

    page_allocator pages = pages_;
    std::vector<page_run> replaced;
    std::vector<pending_write> writes;
    for (std::size_t at = 0; at < next.columns.size(); ++at) {
        auto changed = change.chunks_ | std::views::filter([&](const auto& entry) {
                           return entry.first % next.columns.size() == at;
                       });
        const auto fresh_tops = change.tops_.find(at);
        if (changed.empty() && fresh_tops == change.tops_.end()) {
            continue;
        }
        auto& column = next.columns[at];
        auto held    = read_column_(column);
        if (!held) {
            return std::unexpected(held.error());
        }
        std::map<int32, std::vector<uint8>, std::greater<>> frames;
        std::map<int32, uniform_chunk> uniform;
        for (const auto& frame : column.frames) {
            frames.emplace(frame.level, std::move(held->find(frame.level)->frame));
        }
        for (const auto& run : column.uniform) {
            for (int32 level = run.low; level <= run.high; ++level) {
                uniform.emplace(level, run.value);
            }
        }
        const auto tops = fresh_tops != change.tops_.end() ? fresh_tops->second :
                                                             std::vector<uint8>{};
        bool frames_changed = !std::ranges::equal(tops, held->top_bytes());
        for (const auto& [slot, chunk] : changed) {
            const int32 level = tile_directory::level_of(slot);
            frames_changed |= frames.erase(level) > 0;
            uniform.erase(level);
            if (!chunk) {
                continue;
            }
            if (chunk->kind == stored_chunk_kind::uniform) {
                uniform.emplace(level, chunk->uniform);
            } else {
                frames.emplace(level, chunk->frame);
                frames_changed = true;
            }
        }
        column.uniform = uniform_runs_of(uniform);
        if (!frames_changed) {
            continue;
        }
        replaced.push_back(column.pages);
        std::vector<uint8> bytes = tops;
        column.top_bytes         = static_cast<uint32>(tops.size());
        column.frames.clear();
        for (const auto& [level, frame] : frames) {
            column.frames.push_back({
                .level  = level,
                .offset = static_cast<uint32>(bytes.size()),
                .size   = static_cast<uint32>(frame.size()),
            });
            bytes.insert(bytes.end(), frame.begin(), frame.end());
        }
        column.bytes    = static_cast<uint32>(bytes.size());
        column.checksum = bytes.empty() ? 0 : detail::checksum_of(bytes);
        column.pages    = pages.allocate(pages_for(bytes.size()));
        if (!bytes.empty()) {
            writes.push_back({.pages = column.pages, .bytes = std::move(bytes)});
        }
    }

    auto encoded = write_tile_index(next);
    replaced.push_back(next.pages);
    next.pages = pages.allocate(pages_for(encoded.size()));
    const tile_root root{
        .coord          = tile_,
        .generation     = next.generation,
        .index          = next.pages,
        .index_bytes    = static_cast<uint32>(encoded.size()),
        .index_checksum = detail::checksum_of(encoded),
    };
    writes.push_back({.pages = next.pages, .bytes = std::move(encoded)});

    const auto written = write_runs(*device_, writes);
    if (!written) {
        return std::unexpected(written.error());
    }
    if (auto flushed = device_->flush(); !flushed) {
        return std::unexpected(flushed.error());
    }
    const auto head  = write_tile_root(root);
    const auto place = page_offset(static_cast<uint32>(next.generation % tile_head_pages));
    if (auto done = device_->write_at(place, head); !done) {
        broken_ = true;
        return std::unexpected(done.error());
    }
    if (auto flushed = device_->flush(); !flushed) {
        broken_ = true;
        return std::unexpected(flushed.error());
    }

    for (const page_run run : replaced) {
        pages.release(run);
    }
    pages_ = std::move(pages);
    index_ = std::make_shared<const tile_index>(std::move(next));
    written_ += *written + head.size();
    if (const auto size = device_->size(); size && *size > page_offset(pages_.end())) {
        static_cast<void>(device_->resize(page_offset(pages_.end())));
    }
    return index_;
}

}  // namespace vw::content
