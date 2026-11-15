module vw.world;

import std;
import vw.core;

namespace vw::ecs {

entity_pool::entity_pool(
    uint32 capacity
) {
    identities_.reserve(capacity);
}

auto entity_pool::create() -> entity {
    if (!free_indices_.empty()) [[unlikely]] {
        const uint32 index = free_indices_.back();
        free_indices_.pop_back();
        identities_[index] &= std::numeric_limits<uint32>::max();
        return {index, static_cast<uint32>(identities_[index])};
    }

    const uint32 index = static_cast<uint32>(identities_.size());
    identities_.push_back(0);
    return {index, 0};
}

auto entity_pool::batch_create(
    uint32 count
) -> std::vector<entity> {
    std::vector<entity> result;
    result.reserve(count);
    for (uint32 i = 0; i < count; ++i) {
        result.push_back(create());
    }
    return result;
}

auto entity_pool::destroy(
    entity e
) -> void {
    if (exists(e)) [[likely]] {
        identities_[e.index] = free_state | static_cast<uint32>(e.generation + 1U);
        free_indices_.push_back(e.index);
    }
}

auto entity_pool::batch_destroy(
    const std::vector<entity>& entities
) -> void {
    for (auto e : entities) {
        destroy(e);
    }
}

auto entity_pool::alive_entities() const -> std::vector<entity> {
    std::vector<entity> result;
    result.reserve(identities_.size() - free_indices_.size());
    for (uint32 i = 0; i < identities_.size(); ++i) {
        if (identities_[i] <= std::numeric_limits<uint32>::max()) {
            result.push_back({i, static_cast<uint32>(identities_[i])});
        }
    }
    return result;
}

auto entity_pool::exists(
    entity e
) const -> bool {
    return e.index < identities_.size() &&
        static_cast<uint32>(identities_[e.index]) == e.generation &&
        (identities_[e.index] & free_state) == 0;
}

auto entity_pool::dormant(
    entity e
) const -> bool {
    return e.index < identities_.size() && identities_[e.index] == (dormant_state | e.generation);
}

auto entity_pool::deactivate(
    entity e
) -> void {
    if (has(e)) {
        identities_[e.index] = dormant_state | e.generation;
    }
}

auto entity_pool::reactivate(
    entity e
) -> void {
    if (dormant(e)) {
        identities_[e.index] = e.generation;
    }
}

}  // namespace vw::ecs
