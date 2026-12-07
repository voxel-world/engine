module vw.world.content;

import std;

namespace vw::content {

light_field::light_field(
    uint8 level
)
    : uniform_{level} {}

light_field::light_field(
    std::vector<uint16> table, std::vector<page_type> pages
)
    : table_{std::move(table)}, pages_{std::move(pages)} {}

auto light_field::next_revision_() -> uint64 {
    static std::atomic<uint64> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

auto light_field::spread_table_() -> void {
    table_.assign(page_count, static_cast<uint16>(uniform_ << 1));
}

auto light_field::take_page_(
    uint8 level
) -> uint16 {
    page_type filled{};
    filled.fill(static_cast<uint8>(level | (level << 4)));

    uint16 slot = 0;
    if (!free_.empty()) {
        slot = free_.back();
        free_.pop_back();
        pages_[slot] = filled;
    } else {
        slot = static_cast<uint16>(pages_.size());
        pages_.push_back(filled);
    }
    return static_cast<uint16>(1U | (slot << 1));
}

auto light_field::set(
    int32 x, int32 y, int32 z, uint8 level
) -> void {
    if (level_at(x, y, z) == level) {
        return;
    }
    if (table_.empty()) {
        spread_table_();
    }

    const auto index = static_cast<uint16>(page_of(x, y, z));
    uint16& entry    = table_[index];
    if (!is_mixed(entry)) {
        entry = take_page_(static_cast<uint8>(entry >> 1));
    }
    touched_.push_back(index);

    pack(pages_[entry >> 1], local_of(x, y, z), level);
    revision_ = next_revision_();
}

auto light_field::settle() -> void {
    std::ranges::sort(touched_);
    const auto [repeated, end] = std::ranges::unique(touched_);
    touched_.erase(repeated, end);

    for (const uint16 index : touched_) {
        uint16& entry = table_[index];
        if (!is_mixed(entry)) {
            continue;
        }

        const page_type& packed = pages_[entry >> 1];
        const uint8 first       = packed[0];
        if ((first & 0x0FU) != (first >> 4) ||
            !std::ranges::all_of(packed, [&](uint8 pair) -> bool { return pair == first; })) {
            continue;
        }

        free_.push_back(static_cast<uint16>(entry >> 1));
        entry     = static_cast<uint16>((first & 0x0FU) << 1);
        revision_ = next_revision_();
    }
    touched_.clear();

    if (table_.empty() || free_.size() != pages_.size()) {
        return;
    }

    const uint16 first = table_.front();
    if (std::ranges::all_of(table_, [&](uint16 entry) -> bool { return entry == first; })) {
        uniform_ = static_cast<uint8>(first >> 1);
        table_.clear();
        pages_.clear();
        free_.clear();
    }
}

auto light_field::operator==(
    const light_field& other
) const -> bool {
    for (int32 index = 0; index < page_count; ++index) {
        const uint16 mine   = page_entry(index);
        const uint16 theirs = other.page_entry(index);
        if (is_mixed(mine) != is_mixed(theirs)) {
            return false;
        }
        if (!is_mixed(mine)) {
            if (mine != theirs) {
                return false;
            }
            continue;
        }
        if (mixed_page(mine) != other.mixed_page(theirs)) {
            return false;
        }
    }
    return true;
}

}  // namespace vw::content
