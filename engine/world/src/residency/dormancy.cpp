module vw.world;

import std;
import vw.core;
import vw.world.content;
import :ecs;
import :physics;

namespace vw::ecs {
namespace {

struct commit_scope final {
    bool& active;
    explicit commit_scope(
        bool& value
    )
        : active{value} {
        active = true;
    }
    ~commit_scope() {
        active = false;
    }
};

auto mapped_error(
    dormancy_error error
) -> world_dormancy_error {
    switch (error) {
        case dormancy_error::invalid_entity:
            return world_dormancy_error::invalid_entity;
        case dormancy_error::wrong_state:
            return world_dormancy_error::wrong_state;
        case dormancy_error::duplicate_entity:
            return world_dormancy_error::malformed_group;
        case dormancy_error::unsupported_component:
            return world_dormancy_error::unsupported_component;
        case dormancy_error::component_conflict:
            return world_dormancy_error::component_conflict;
    }
    std::terminate();
}

}  // namespace

auto world::collect_dormancy_group_(
    entity root
) const -> std::expected<std::vector<entity>, world_dormancy_error> {
    if (!registry_.exists(root)) {
        return std::unexpected{world_dormancy_error::invalid_entity};
    }
    if (!registry_.alive(root)) {
        return std::unexpected{world_dormancy_error::wrong_state};
    }
    if (const auto* links = registry_.try_get<hierarchy_component>(root);
        links != nullptr && links->has_parent()) {
        return std::unexpected{world_dormancy_error::not_root};
    }
    if (++dormancy_visit_stamp_ == 0) {
        for (auto& visit : dormancy_visits_) {
            visit.stamp = 0;
        }
        ++dormancy_visit_stamp_;
    }
    const auto remember = [&](entity ent) {
        if (dormancy_visits_.size() <= ent.index) {
            dormancy_visits_.resize(static_cast<std::size_t>(ent.index) + 1);
        }
        auto& visit = dormancy_visits_[ent.index];
        if (visit.stamp == dormancy_visit_stamp_ && visit.member == ent) {
            return false;
        }
        visit = {ent, dormancy_visit_stamp_};
        return true;
    };
    std::vector<entity> members{root};
    remember(root);
    for (std::size_t index = 0; index < members.size(); ++index) {
        const entity ent = members[index];
        if (registry_.has<fixture_component>(ent) || registry_.has<world_grid_component>(ent) ||
            registry_.has<world_view_component>(ent)) {
            return std::unexpected{world_dormancy_error::unsupported_component};
        }
        const auto* links = registry_.try_get<hierarchy_component>(ent);
        if (links == nullptr) {
            continue;
        }
        for (const entity child : links->children) {
            const auto* below = registry_.try_get<hierarchy_component>(child);
            if (!registry_.alive(child) || below == nullptr || below->parent != ent ||
                !remember(child)) {
                return std::unexpected{world_dormancy_error::malformed_group};
            }
            members.push_back(child);
        }
    }
    return members;
}

auto world::check_dormancy_links_(
    std::span<const entity> members
) const -> std::expected<void, world_dormancy_error> {
    std::vector<entity> sorted{members.begin(), members.end()};
    std::ranges::sort(sorted, [](entity left, entity right) { return left < right; });
    const auto included = [&](entity ent) {
        return std::binary_search(sorted.begin(), sorted.end(), ent);
    };
    const auto closed = [&](entity from, entity to) {
        return !to.is_valid() || included(from) == included(to);
    };
    for (const entity ent : registry_.alive_entities()) {
        if (const auto* links = registry_.try_get<hierarchy_component>(ent)) {
            if (!closed(ent, links->parent)) {
                return std::unexpected{world_dormancy_error::external_reference};
            }
            for (const entity child : links->children) {
                if (!closed(ent, child)) {
                    return std::unexpected{world_dormancy_error::external_reference};
                }
            }
        }
        if (const auto* sockets = registry_.try_get<socket_component>(ent)) {
            for (const auto& point : sockets->sockets) {
                for (const auto& attachment : point.attached) {
                    if (!closed(ent, attachment.item)) {
                        return std::unexpected{world_dormancy_error::external_reference};
                    }
                }
            }
        }
        if (const auto* slot = registry_.try_get<variant_slot_component>(ent)) {
            for (const entity content : slot->content) {
                if (!closed(ent, content)) {
                    return std::unexpected{world_dormancy_error::external_reference};
                }
            }
        }
        if (const auto* content = registry_.try_get<slot_content_component>(ent);
            content != nullptr && !closed(ent, content->owner)) {
            return std::unexpected{world_dormancy_error::external_reference};
        }
    }
    const auto& animations = system<animation_system>();
    for (const auto& [root, targets] : animations.target_maps_) {
        for (const auto& target : targets) {
            if (!closed(root, target.second)) {
                return std::unexpected{world_dormancy_error::external_reference};
            }
        }
    }
    for (const auto& binding : animations.bindings_) {
        for (const entity target : binding.targets) {
            if (!closed(binding.root, target)) {
                return std::unexpected{world_dormancy_error::external_reference};
            }
        }
        for (const entity target : binding.prev_targets) {
            if (!closed(binding.root, target)) {
                return std::unexpected{world_dormancy_error::external_reference};
            }
        }
    }
    const auto& physics = system<physics_system>();
    for (const auto& fixed : physics.direct_fixed_) {
        if (physics.space_.contains(fixed.body) && included(fixed.owner)) {
            return std::unexpected{world_dormancy_error::unsupported_component};
        }
    }
    for (const uint64 key : physics.active_driven_) {
        const auto& held =
            physics.driven_of_[static_cast<std::size_t>(key / physics_system::most_driven_boxes)]
                              [static_cast<std::size_t>(key % physics_system::most_driven_boxes)];
        if (included(held.owner) != included(held.simulation_owner)) {
            return std::unexpected{world_dormancy_error::external_reference};
        }
    }
    return {};
}

auto world::deactivate(
    entity root
) -> std::expected<void, world_dormancy_error> {
    if (updating_ || lifecycle_committing_ || lifecycle_sealed_) {
        return std::unexpected{world_dormancy_error::busy};
    }
    if (installed_systems_ != dormancy_supported_systems_) {
        return std::unexpected{world_dormancy_error::unsupported_system};
    }
    auto members = collect_dormancy_group_(root);
    if (!members) {
        return std::unexpected{members.error()};
    }
    if (const auto links = check_dormancy_links_(*members); !links) {
        return links;
    }
    auto physical = system<physics_system>().capture_dormancy_(*members);
    if (!physical) {
        return std::unexpected{
            physical.error() == physics_dormancy_error::external_owner ?
                world_dormancy_error::external_reference :
                world_dormancy_error::component_conflict
        };
    }
    const std::size_t needed = dormant_units_.size() + 1;
    if (needed > dormant_units_.capacity()) {
        const std::size_t capacity = dormant_units_.capacity();
        dormant_units_.reserve(std::max(needed, capacity + (capacity / 2) + 1));
    }
    uint32 largest_index = 0;
    for (const entity ent : *members) {
        largest_index = std::max(largest_index, ent.index);
    }
    if (dormant_members_.size() <= largest_index) {
        dormant_members_.resize(static_cast<std::size_t>(largest_index) + 1);
    }
    const commit_scope committing{lifecycle_committing_};
    const auto parked = registry_.deactivate(*members);
    if (!parked) {
        return std::unexpected{mapped_error(parked.error())};
    }
    const uint32 slot = static_cast<uint32>(dormant_units_.size());
    dormant_units_.push_back({root, std::move(*members), std::move(*physical)});
    const auto& unit = dormant_units_.back();
    for (const entity ent : unit.members) {
        dormant_members_[ent.index] = {ent, root, slot};
    }
    system<model_system>().suspend_(unit.members);
    system<animation_system>().suspend_(unit.members);
    system<transform_system>().suspend_(unit.members);
    system<physics_system>().suspend_(unit.physics);
    for (const entity ent : unit.members) {
        system<spatial_system>().cleanup(ent);
        registry_.notify_changed<model_component>(ent);
        registry_.notify_changed<model_bounds_component>(ent);
        registry_.notify_changed<shown_transform>(ent);
    }
    return {};
}

auto world::dormant_unit_slot_(
    entity root
) const -> std::size_t {
    if (root.index >= dormant_members_.size()) {
        return dormant_units_.size();
    }
    const auto& member = dormant_members_[root.index];
    if (member.member != root || member.root != root || member.slot >= dormant_units_.size() ||
        dormant_units_[member.slot].root != root) {
        return dormant_units_.size();
    }
    return member.slot;
}

auto world::erase_dormant_unit_(
    std::size_t slot
) -> void {
    for (const entity ent : dormant_units_[slot].members) {
        dormant_members_[ent.index] = {};
    }
    if (slot + 1 != dormant_units_.size()) {
        dormant_units_[slot] = std::move(dormant_units_.back());
        for (const entity ent : dormant_units_[slot].members) {
            dormant_members_[ent.index].slot = static_cast<uint32>(slot);
        }
    }
    dormant_units_.pop_back();
}

auto world::reactivate(
    entity root
) -> std::expected<void, world_dormancy_error> {
    if (updating_ || lifecycle_committing_ || lifecycle_sealed_) {
        return std::unexpected{world_dormancy_error::busy};
    }
    if (installed_systems_ != dormancy_supported_systems_) {
        return std::unexpected{world_dormancy_error::unsupported_system};
    }
    if (!registry_.exists(root)) {
        return std::unexpected{world_dormancy_error::invalid_entity};
    }
    const auto slot = dormant_unit_slot_(root);
    if (slot == dormant_units_.size()) {
        return std::unexpected{
            registry_.dormant(root) ?
                world_dormancy_error::not_root :
                world_dormancy_error::wrong_state
        };
    }
    const auto& unit = dormant_units_[slot];
    if (const auto links = check_dormancy_links_(unit.members); !links) {
        return links;
    }
    const commit_scope committing{lifecycle_committing_};
    const auto restored = registry_.reactivate(unit.members);
    if (!restored) {
        return std::unexpected{mapped_error(restored.error())};
    }
    system<transform_system>().resume_(unit.members);
    system<model_system>().resume_(unit.members);
    system<spatial_system>().resume_(unit.members);
    system<physics_system>().resume_(unit.members, unit.physics);
    system<animation_system>().resume_(unit.members);
    erase_dormant_unit_(slot);
    return {};
}

auto world::destroy_dormant_unit_(
    std::size_t slot
) noexcept -> void {
    if (lifecycle_committing_) {
        std::terminate();
    }
    const commit_scope committing{lifecycle_committing_};
    const auto restored = registry_.reactivate(dormant_units_[slot].members);
    if (!restored) {
        std::terminate();
    }
    auto members = std::move(dormant_units_[slot].members);
    for (const entity ent : members) {
        dormant_members_[ent.index] = {};
    }
    erase_dormant_unit_(slot);
    for (auto it = members.rbegin(); it != members.rend(); ++it) {
        detach_components_(*it);
        registry_.destroy(*it);
    }
}

}  // namespace vw::ecs
