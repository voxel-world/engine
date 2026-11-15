module vw.world;

import std;
import vw.core;

namespace vw::ecs {

auto pool_base::prepare_slots_(
    uint32 count, uint32 largest_index
) -> uint32 {
    constexpr uint64 limit = std::numeric_limits<uint32>::max();
    const uint64 needed    = static_cast<uint64>(dense_entities_.size()) + count;
    if (needed > limit) {
        throw std::length_error("component transfer exceeds the pool index range");
    }
    uint64 capacity = std::min(static_cast<uint64>(dense_entities_.capacity()), limit);
    if (needed > capacity) {
        capacity = std::max(needed, std::min(limit, capacity + (capacity / 2) + 1));
        dense_entities_.reserve(static_cast<std::size_t>(capacity));
    }
    if (largest_index >= sparse_indices_.size()) {
        sparse_indices_.resize(static_cast<std::size_t>(largest_index) + 1, entity::invalid_index);
    }
    return static_cast<uint32>(capacity);
}

auto pool_base::reserve_slot_(
    entity e
) -> slot {
    if (e.index >= sparse_indices_.size()) [[unlikely]] {
        sparse_indices_.resize(e.index + 1, entity::invalid_index);
    }

    if (has(e)) [[unlikely]] {
        return {.index = sparse_indices_[e.index], .fresh = false};
    }

    const auto index = static_cast<uint32>(dense_entities_.size());
    dense_entities_.push_back(e);
    sparse_indices_[e.index] = index;

    return {.index = index, .fresh = true};
}

auto pool_base::release_slot_(
    entity e
) -> removal {
    if (!has(e)) [[unlikely]] {
        return {};
    }

    const uint32 index = sparse_indices_[e.index];
    const auto last    = static_cast<uint32>(dense_entities_.size() - 1);

    if (index != last) {
        dense_entities_[index]                        = dense_entities_[last];
        sparse_indices_[dense_entities_[index].index] = index;
    }

    dense_entities_.pop_back();
    sparse_indices_[e.index] = entity::invalid_index;

    return {.index = index, .last = last};
}

auto pool_base::clear_slots_() -> void {
    dense_entities_.clear();
    std::ranges::fill(sparse_indices_, entity::invalid_index);
}

}  // namespace vw::ecs
