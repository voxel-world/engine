module vw.world.content;

import std;
import vw.core;

namespace vw::content {

auto column_record::stone_at(
    int32 chunk_y
) const -> voxel {
    if (!stone_.has(chunk_y)) {
        return {};
    }
    const auto after = std::ranges::upper_bound(runs_, chunk_y, {}, &stone_run::low);
    return after == runs_.begin() ? voxel{} : std::prev(after)->value;
}

auto column_record::set_data(
    int32 chunk_y
) -> void {
    data_.set(chunk_y);
    stone_.clear(chunk_y);
    dark_.clear(chunk_y);
}

auto column_record::set_data(
    const level_set& levels
) -> void {
    data_  = data_ | levels;
    stone_ = stone_ & ~levels;
    dark_  = dark_ & ~levels;
}

auto column_record::set_stone(
    int32 chunk_y, voxel value
) -> void {
    if (!inside_world_height(chunk_y) || value.is_empty()) {
        return;
    }
    set_air(chunk_y);
    stone_.set(chunk_y);
    const auto after = std::ranges::upper_bound(runs_, chunk_y, {}, &stone_run::low);
    if (after != runs_.begin()) {
        auto& before = *std::prev(after);
        if (chunk_y <= before.high) {
            if (before.value == value) {
                return;
            }
            const stone_run tail{.low = chunk_y + 1, .high = before.high, .value = before.value};
            before.high   = chunk_y - 1;
            const auto at = before.high < before.low ? runs_.erase(std::prev(after)) : after;
            const auto placed =
                runs_.insert(at, {.low = chunk_y, .high = chunk_y, .value = value});
            if (tail.low <= tail.high) {
                runs_.insert(std::next(placed), tail);
            }
            return;
        }
        if (before.high + 1 == chunk_y && before.value == value) {
            before.high = chunk_y;
            return;
        }
    }
    runs_.insert(after, {.low = chunk_y, .high = chunk_y, .value = value});
}

auto column_record::set_dark(
    int32 chunk_y
) -> void {
    if (!data_.has(chunk_y) && !stone_.has(chunk_y)) {
        dark_.set(chunk_y);
    }
}

auto column_record::set_air(
    int32 chunk_y
) -> void {
    data_.clear(chunk_y);
    stone_.clear(chunk_y);
    dark_.clear(chunk_y);
}

auto tile_directory::data_count() const -> int32 {
    return std::ranges::fold_left(columns_, 0, [](int32 total, const column_record& column) {
        return total + column.data().count();
    });
}

auto tile_directory::stone_count() const -> int32 {
    return std::ranges::fold_left(columns_, 0, [](int32 total, const column_record& column) {
        return total + column.stone().count();
    });
}

}  // namespace vw::content
