module vw.world;

import std;
import vw.core;

namespace vw::ecs::detail {

auto next_component_id() -> uint32 {
    static std::atomic<uint32> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace vw::ecs::detail

namespace vw::ecs {
namespace {

constexpr uint32 read_reader_bits = 24;
constexpr uint64 read_reader_mask = (uint64{1} << read_reader_bits) - 1;

const std::vector<entity> no_entities;

}  // namespace

auto registry::create() -> entity {
    return entity_pool_.create();
}

auto registry::batch_create(
    uint32 count
) -> std::vector<entity> {
    return entity_pool_.batch_create(count);
}

auto registry::destroy(
    entity e
) -> void {
    if (!exists(e)) {
        return;
    }
    destroy_components_(e);
    destroyed_set_.push_back(e);
    if (!updating_changes_) {
        pending_destroyed_.push_back(e);
    }
    entity_pool_.destroy(e);
}

auto registry::batch_destroy(
    const std::vector<entity>& entities
) -> void {
    for (const entity e : entities) {
        destroy(e);
    }
}

auto registry::deactivate(
    std::span<const entity> entities
) -> std::expected<void, dormancy_error> {
    return transition_(entities, false);
}

auto registry::reactivate(
    std::span<const entity> entities
) -> std::expected<void, dormancy_error> {
    return transition_(entities, true);
}

auto registry::transition_(
    std::span<const entity> entities, bool restore
) -> std::expected<void, dormancy_error> {
    if (entities.empty()) {
        return {};
    }
    std::vector<entity> members{entities.begin(), entities.end()};
    std::ranges::sort(members, [](entity left, entity right) { return left < right; });
    if (std::ranges::adjacent_find(members) != members.end()) {
        return std::unexpected{dormancy_error::duplicate_entity};
    }
    for (const entity e : members) {
        if (!exists(e)) {
            return std::unexpected{dormancy_error::invalid_entity};
        }
        if (dormant(e) != restore) {
            return std::unexpected{dormancy_error::wrong_state};
        }
    }
    struct transfer final {
        uint32 component;
        uint32 count;
        pool_base* source;
        pool_base* destination;
    };
    auto& sources      = restore ? dormant_pools_ : pools_;
    auto& destinations = restore ? pools_ : dormant_pools_;
    std::vector<transfer> transfers;
    transfers.reserve(sources.size());
    for (uint32 id = 0; id < sources.size(); ++id) {
        auto* source      = sources[id].get();
        auto* destination = destinations[id].get();
        uint32 count      = 0;
        for (const entity e : members) {
            if (destination != nullptr && destination->has(e)) {
                return std::unexpected{dormancy_error::component_conflict};
            }
            count += source != nullptr && source->has(e) ? 1U : 0U;
        }
        if (count == 0) {
            continue;
        }
        if (!source->transfer_supported()) {
            return std::unexpected{dormancy_error::unsupported_component};
        }
        if (destination == nullptr) {
            destinations[id] = source->make_empty();
            destination      = destinations[id].get();
        }
        if (!source->compatible_with(*destination)) {
            return std::unexpected{dormancy_error::component_conflict};
        }
        transfers.push_back({id, count, source, destination});
    }
    const uint32 largest_index = members.back().index;
    for (const auto& transfer : transfers) {
        transfer.destination->prepare_insert(transfer.count, largest_index);
        if (restore) {
            changed_sets_[transfer.component].prepare_insert(transfer.count, largest_index);
            if (!updating_changes_) {
                pending_changed_sets_[transfer.component].prepare_insert(
                    transfer.count, largest_index
                );
            }
            request_sets_[transfer.component].prepare_insert(transfer.count, largest_index);
        }
    }
    for (const auto& transfer : transfers) {
        for (const entity e : members) {
            if (transfer.source->has(e)) {
                transfer.source->move_to(e, *transfer.destination);
            }
        }
    }
    for (const entity e : members) {
        if (restore) {
            entity_pool_.reactivate(e);
        } else {
            entity_pool_.deactivate(e);
            for (auto& set : changed_sets_) {
                set.erase(e);
            }
            for (auto& set : pending_changed_sets_) {
                set.erase(e);
            }
            for (auto& set : request_sets_) {
                set.erase(e);
            }
        }
    }
    if (restore) {
        for (const auto& transfer : transfers) {
            for (const entity e : members) {
                if (transfer.destination->has(e)) {
                    record_changed_(transfer.component, e);
                    request_sets_[transfer.component].insert(e);
                }
            }
        }
    }
    return {};
}

auto registry::alive_entities() const -> std::vector<entity> {
    return entity_pool_.alive_entities();
}

auto registry::destroyed() const -> const std::vector<entity>& {
    return destroyed_set_;
}

auto registry::ensure_pool(
    uint32 component_id, component_layout layout
) -> dynamic_pool& {
    auto& slot = pool_slot_(component_id);
    if (slot == nullptr) {
        slot = std::make_unique<dynamic_pool>(layout);
    }
    return static_cast<dynamic_pool&>(*slot);
}

auto registry::pool_slot_(
    uint32 component_id
) -> std::unique_ptr<pool_base>& {
    ensure_id_slot_(component_id);
    return pools_[component_id];
}

auto registry::pool_count() const -> uint32 {
    return static_cast<uint32>(pools_.size());
}

auto registry::remove_all(
    entity e
) -> void {
    if (!alive(e)) {
        return;
    }
    for (auto& pool : pools_) {
        if (pool != nullptr) {
            pool->remove(e);
        }
    }
}

auto registry::destroy_components_(
    entity e
) -> void {
    for (auto& pool : pools_) {
        if (pool != nullptr) {
            pool->remove(e);
        }
    }
    for (auto& pool : dormant_pools_) {
        if (pool != nullptr) {
            pool->remove(e);
        }
    }
}

auto registry::collect_components(
    entity e, std::vector<uint32>& ids_out
) const -> void {
    for (uint32 id = 0; id < pools_.size(); ++id) {
        if (pools_[id] != nullptr && pools_[id]->has(e)) {
            ids_out.push_back(id);
        }
    }
}

auto registry::add_change_dep(
    uint32 component_id, uint32 dependent_id
) -> void {
    ensure_id_slot_(component_id);
    ensure_id_slot_(dependent_id);
    auto& deps = change_deps_[component_id];
    if (std::ranges::find(deps, dependent_id) == deps.end()) {
        deps.push_back(dependent_id);
    }
}

auto registry::notify_changed(
    uint32 component_id, entity e
) -> void {
    ensure_id_slot_(component_id);
    record_changed_(component_id, e);

    const uint64 read   = changed_reads_[component_id].load(std::memory_order_relaxed);
    const uint32 reader = static_cast<uint32>(read & read_reader_mask);
    if ((read >> read_reader_bits) == change_tick_ && change_actor_ != no_change_actor &&
        reader != change_actor_) [[unlikely]] {
        const late_change late{
            .component_id = component_id, .reader = reader, .writer = change_actor_
        };
        if (!std::ranges::contains(late_changes_, late)) {
            late_changes_.push_back(late);
        }
    }

    for (uint32 dep : change_deps_[component_id]) {
        const auto* pool = try_pool(dep);
        if (pool != nullptr && pool->has(e)) {
            request_sets_[dep].insert(e);
        }
    }
}

auto registry::record_changed_(
    uint32 component_id, entity e
) -> void {
    changed_sets_[component_id].insert(e);
    if (!updating_changes_) {
        pending_changed_sets_[component_id].insert(e);
    }
}

auto registry::watch(
    uint32 component_id
) -> void {
    if (component_id >= watched_.size()) {
        watched_.resize(static_cast<std::size_t>(component_id) + 1, 0);
    }
    watched_[component_id] = 1;
}

auto registry::request_change(
    uint32 component_id, entity e
) -> void {
    ensure_id_slot_(component_id);
    request_sets_[component_id].insert(e);
}

auto registry::changed_set(
    uint32 component_id
) const -> const std::vector<entity>& {
    if (component_id >= changed_sets_.size()) {
        return no_entities;
    }
    mark_read_(component_id);
    return changed_sets_[component_id].view();
}

auto registry::mark_read_(
    uint32 component_id
) const -> void {
    if (change_actor_ == no_change_actor) {
        return;
    }
    auto& mark       = changed_reads_[component_id];
    const uint64 now = (change_tick_ << read_reader_bits) | (change_actor_ & read_reader_mask);
    uint64 seen      = mark.load(std::memory_order_relaxed);
    while ((seen >> read_reader_bits) != change_tick_) {
        if (mark.compare_exchange_weak(seen, now, std::memory_order_relaxed)) {
            return;
        }
    }
}

auto registry::open_change_tick() -> void {
    ++change_tick_;
}

auto registry::set_change_actor(
    uint32 actor
) -> void {
    change_actor_ = actor;
}

auto registry::late_changes() const -> std::span<const late_change> {
    return late_changes_;
}

auto registry::requested_set(
    uint32 component_id
) const -> const std::vector<entity>& {
    if (component_id >= request_sets_.size()) {
        return no_entities;
    }
    return request_sets_[component_id].view();
}

auto registry::clear_requested(
    uint32 component_id
) -> void {
    ensure_id_slot_(component_id);
    request_sets_[component_id].clear();
}

auto registry::memory_bytes() const -> std::size_t {
    std::size_t total = 0;
    for (const auto& pool : pools_) {
        if (pool != nullptr) {
            total += pool->memory_bytes();
        }
    }
    for (const auto& pool : dormant_pools_) {
        if (pool != nullptr) {
            total += pool->memory_bytes();
        }
    }
    return total;
}

auto registry::clear_changed() -> void {
    for (auto& set : changed_sets_) {
        set.clear();
    }
    for (auto& set : pending_changed_sets_) {
        set.clear();
    }
    destroyed_set_.clear();
    pending_destroyed_.clear();
}

auto registry::begin_update() -> void {
    for (std::size_t index = 0; index < changed_sets_.size(); ++index) {
        changed_sets_[index].clear();
        changed_sets_[index].swap(pending_changed_sets_[index]);
    }
    destroyed_set_.clear();
    destroyed_set_.swap(pending_destroyed_);
    updating_changes_ = true;
}

auto registry::end_update() -> void {
    updating_changes_ = false;
}

auto registry::ensure_id_slot_(
    uint32 component_id
) -> void {
    const std::size_t needed = static_cast<std::size_t>(component_id) + 1;
    if (needed > pools_.size()) {
        pools_.resize(needed);
        dormant_pools_.resize(needed);
        change_deps_.resize(needed);
        request_sets_.resize(needed);
        changed_sets_.resize(needed);
        pending_changed_sets_.resize(needed);
        while (changed_reads_.size() < needed) {
            changed_reads_.emplace_back(0);
        }
    }
}

}  // namespace vw::ecs
