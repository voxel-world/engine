module vw.world;

import std;
import vw.core;
import :ecs;
import :physics;

namespace vw::ecs {

namespace {

auto next_cover_revision() -> uint64 {
    static std::atomic<uint64> next{0};
    return next.fetch_add(1, std::memory_order_relaxed) + 1;
}

}  // namespace

auto placement_index::ensure_cover_chunk_(
    vec3i coord
) -> cover_chunk& {
    auto* stored = cover_chunks_.try_emplace(coord).first;
    if (*stored == nullptr) {
        *stored = std::make_unique<cover_chunk>();
        cover_columns_.try_emplace({coord.x, coord.z}).first->push_back(coord.y);
    }
    return **stored;
}

auto placement_index::erase_cover_chunk_(
    vec3i coord
) -> void {
    const auto* stored = cover_chunks_.find(coord);
    if (stored == nullptr) {
        return;
    }
    cover_count_ -= (*stored)->packed.size();
    cover_chunks_.erase(coord);
    const vec2i column{coord.x, coord.z};
    auto* levels = cover_columns_.find(column);
    std::erase(*levels, coord.y);
    if (levels->empty()) {
        cover_columns_.erase(column);
    }
}

auto placement_index::set_cover(
    vec3i occupied_cell, uint8 form
) -> bool {
    if (occupied_cell.y == std::numeric_limits<int32>::min()) {
        return false;
    }
    const vec3i support = occupied_cell - vec3i{0, 1, 0};
    const vec3i coord{support.x >> 6, support.y >> 6, support.z >> 6};
    const uint32 key = cover_key_({support.x & 63, support.y & 63, support.z & 63});
    auto* stored     = cover_chunks_.find(coord);
    if (stored == nullptr) {
        if (form == 0) {
            return false;
        }
        invalidate_cover_();
        auto& held = ensure_cover_chunk_(coord);
        held.packed.push_back(key | form);
        held.revision = next_cover_revision();
        ++cover_count_;
        return true;
    }
    auto& held        = **stored;
    const auto found  = std::ranges::lower_bound(held.packed, key);
    const bool exists = found != held.packed.end() && (*found & 0xFFFFFF00U) == key;
    if ((!exists && form == 0) || (exists && (*found & 255U) == form)) {
        return false;
    }
    invalidate_cover_();
    if (form == 0) {
        if (held.packed.size() == 1) {
            erase_cover_chunk_(coord);
            return true;
        }
        held.packed.erase(found);
        --cover_count_;
    } else if (exists) {
        *found = key | form;
    } else {
        held.packed.insert(found, key | form);
        ++cover_count_;
    }
    held.revision = next_cover_revision();
    return true;
}

auto placement_index::touch_cover_look(
    vec3i support_chunk
) -> void {
    if (auto* stored = cover_chunks_.find(support_chunk)) {
        (*stored)->look_revision = next_cover_revision();
    }
}

auto placement_index::replace_cover(
    vec3i support_chunk, std::span<const cover_entry> entries
) -> std::expected<bool, placement_error> {
    constexpr int32 low  = std::numeric_limits<int32>::min() >> 6;
    constexpr int32 high = std::numeric_limits<int32>::max() >> 6;
    if (support_chunk.x < low || support_chunk.y < low || support_chunk.z < low ||
        support_chunk.x > high || support_chunk.y > high || support_chunk.z > high) {
        return std::unexpected(placement_error::invalid_footprint);
    }
    std::vector<uint32> packed;
    packed.reserve(entries.size());
    for (const auto& entry : entries) {
        const auto at = entry.support;
        if (at.x < 0 || at.y < 0 || at.z < 0 || at.x >= 64 || at.y >= 64 || at.z >= 64 ||
            entry.form == 0 || (support_chunk.y == high && at.y == 63)) {
            return std::unexpected(placement_error::invalid_footprint);
        }
        packed.push_back(cover_key_(at) | entry.form);
    }
    std::ranges::sort(packed);
    if (std::adjacent_find(packed.begin(), packed.end(), [](uint32 a, uint32 b) {
            return (a >> 8) == (b >> 8);
        }) != packed.end()) {
        return std::unexpected(placement_error::invalid_footprint);
    }
    auto* stored = cover_chunks_.find(support_chunk);
    if (stored == nullptr && packed.empty()) {
        return false;
    }
    if (stored != nullptr && (*stored)->packed == packed) {
        return false;
    }
    invalidate_cover_();
    if (packed.empty()) {
        erase_cover_chunk_(support_chunk);
        return true;
    }
    auto& held = ensure_cover_chunk_(support_chunk);
    cover_count_ -= held.packed.size();
    cover_count_ += packed.size();
    held.packed   = std::move(packed);
    held.revision = next_cover_revision();
    return true;
}

auto placement_index::erase_cover_column(
    vec2i column
) -> void {
    auto* levels = cover_columns_.find(column);
    if (levels == nullptr) {
        return;
    }
    invalidate_cover_();
    for (const int32 y : *levels) {
        const vec3i coord{column.x, y, column.y};
        const auto* stored = cover_chunks_.find(coord);
        cover_count_ -= (*stored)->packed.size();
        cover_chunks_.erase(coord);
    }
    cover_columns_.erase(column);
}

auto placement_index::erase_cover_chunk(
    vec3i coord
) -> void {
    if (cover_chunks_.find(coord) == nullptr) {
        return;
    }
    invalidate_cover_();
    erase_cover_chunk_(coord);
}

auto placement_index::reserve(
    const physics::cell_box& cells, entity owner
) -> bool {
    if (!owner.is_valid() || cells.low.x > cells.high.x || cells.low.y > cells.high.y ||
        cells.low.z > cells.high.z) {
        return false;
    }
    for (int64 y = cells.low.y; y <= cells.high.y; ++y) {
        for (int64 z = cells.low.z; z <= cells.high.z; ++z) {
            for (int64 x = cells.low.x; x <= cells.high.x; ++x) {
                const entity current =
                    at({static_cast<int32>(x), static_cast<int32>(y), static_cast<int32>(z)});
                if (current.is_valid() && current != owner) {
                    return false;
                }
            }
        }
    }
    invalidate_();
    for (int64 y = cells.low.y; y <= cells.high.y; ++y) {
        for (int64 z = cells.low.z; z <= cells.high.z; ++z) {
            for (int64 x = cells.low.x; x <= cells.high.x; ++x) {
                put_({static_cast<int32>(x), static_cast<int32>(y), static_cast<int32>(z)}, owner);
            }
        }
    }
    return true;
}

auto placement_index::put_(
    vec3i cell, entity owner
) -> void {
    auto* stored = chunks_.try_emplace({cell.x >> 6, cell.y >> 6, cell.z >> 6}).first;
    if (*stored == nullptr) {
        *stored = std::make_unique<chunk_pages>();
    }
    auto* chunk  = stored->get();
    uint16& slot = chunk->directory[page_of_(cell)];
    if (slot == missing_page) {
        slot = static_cast<uint16>(chunk->pages.size());
        chunk->pages.emplace_back();
    }
    auto& held        = chunk->pages[slot];
    const uint32 bit  = bit_of_(cell);
    const uint64 mask = uint64{1} << (bit & 63U);
    if ((held.occupied[bit >> 6] & mask) != 0) {
        return;
    }
    const uint32 rank = rank_(held, bit);
    held.owners.insert(held.owners.begin() + rank, owner);
    held.occupied[bit >> 6] |= mask;
}

auto placement_index::erase(
    const physics::cell_box& cells, entity owner
) -> void {
    invalidate_();
    for (int64 y = cells.low.y; y <= cells.high.y; ++y) {
        for (int64 z = cells.low.z; z <= cells.high.z; ++z) {
            for (int64 x = cells.low.x; x <= cells.high.x; ++x) {
                erase_(
                    {static_cast<int32>(x), static_cast<int32>(y), static_cast<int32>(z)}, owner
                );
            }
        }
    }
}

auto placement_index::erase_(
    vec3i cell, entity owner
) -> void {
    const vec3i coord{cell.x >> 6, cell.y >> 6, cell.z >> 6};
    auto* stored = chunks_.find(coord);
    if (stored == nullptr) {
        return;
    }
    auto* chunk  = stored->get();
    uint16& slot = chunk->directory[page_of_(cell)];
    if (slot == missing_page) {
        return;
    }
    auto& held        = chunk->pages[slot];
    const uint32 bit  = bit_of_(cell);
    const uint64 mask = uint64{1} << (bit & 63U);
    if ((held.occupied[bit >> 6] & mask) == 0) {
        return;
    }
    const uint32 rank = rank_(held, bit);
    if (held.owners[rank] != owner) {
        return;
    }
    held.owners.erase(held.owners.begin() + rank);
    held.occupied[bit >> 6] &= ~mask;
    if (!held.owners.empty()) {
        return;
    }
    const auto last = static_cast<uint16>(chunk->pages.size() - 1);
    if (slot != last) {
        chunk->pages[slot] = std::move(chunk->pages.back());
        for (uint16& indexed : chunk->directory) {
            if (indexed == last) {
                indexed = slot;
                break;
            }
        }
    }
    chunk->pages.pop_back();
    slot = missing_page;
    if (chunk->pages.empty()) {
        chunks_.erase(coord);
    }
}

auto placement_index::page_count() const -> uint32 {
    uint32 count = 0;
    chunks_.for_each([&](const vec3i&, const std::unique_ptr<chunk_pages>& chunk) {
        count += static_cast<uint32>(chunk->pages.size());
    });
    return count;
}

auto placement_index::owners_in(
    vec3i coord, std::vector<entity>& owners
) const -> void {
    if (chunks_.size() == 0) {
        return;
    }
    if (const auto* chunk = chunks_.find(coord)) {
        for (const auto& page : (*chunk)->pages) {
            owners.insert(owners.end(), page.owners.begin(), page.owners.end());
        }
    }
}

}  // namespace vw::ecs
