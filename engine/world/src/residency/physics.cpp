module vw.world;

import std;
import vw.core;
import vw.world.content;
import :ecs;
import :physics;

namespace vw::ecs {
namespace {

auto body_less(
    physics::body_id left, physics::body_id right
) -> bool {
    return left.index != right.index ?
        left.index < right.index :
        left.generation < right.generation;
}

auto same_description(
    const physics::body_desc& left, const physics::body_desc& right
) -> bool {
    return left.box.center == right.box.center && left.box.half == right.box.half &&
        left.box.axes == right.box.axes && left.layer == right.layer && left.owner == right.owner &&
        left.motion == right.motion && left.matter.mass == right.matter.mass &&
        left.matter.friction == right.matter.friction &&
        left.matter.shoves == right.matter.shoves && left.collides_with == right.collides_with &&
        left.still == right.still;
}

auto support_region(
    const physics::oriented_box& box, float32 margin
) -> std::optional<spatial::aabb> {
    auto bounds = physics::bounds_of(box);
    const vec3f padding{margin, margin, margin};
    bounds.min = bounds.min - padding;
    bounds.max = bounds.max + padding;
    const physics::body_state query{
        .description = {.box = physics::upright_box(bounds.min, bounds.max)}
    };
    return physics::valid_body_state(query) ? std::optional{bounds} : std::nullopt;
}

auto terrain_changed(
    const world_grid_system& context,
    const physics_dormancy_state& state,
    const spatial::aabb& bounds
) -> bool {
    const auto* grid = context.grid();
    if (context.context_epoch() != state.grid_epoch ||
        (grid != nullptr) != state.occupancy_serial.has_value()) {
        return true;
    }
    if (grid == nullptr) {
        return false;
    }
    const auto changes = grid->occupancy_changes_since(*state.occupancy_serial);
    if (!changes) {
        return true;
    }
    const float64 units = static_cast<float64>(grid->world_units_per_voxel()) * chunk::size;
    const int64 low_x = static_cast<int64>(std::floor(static_cast<float64>(bounds.min.x) / units));
    const int64 low_y = static_cast<int64>(std::floor(static_cast<float64>(bounds.min.y) / units));
    const int64 low_z = static_cast<int64>(std::floor(static_cast<float64>(bounds.min.z) / units));
    const int64 high_x =
        static_cast<int64>(std::ceil(static_cast<float64>(bounds.max.x) / units)) - 1;
    const int64 high_y =
        static_cast<int64>(std::ceil(static_cast<float64>(bounds.max.y) / units)) - 1;
    const int64 high_z =
        static_cast<int64>(std::ceil(static_cast<float64>(bounds.max.z) / units)) - 1;
    return std::ranges::any_of(*changes, [&](const occupancy_change& change) {
        return change.chunk.x >= low_x && change.chunk.x <= high_x && change.chunk.z >= low_z &&
            change.chunk.z <= high_z &&
            (change.whole_column || (change.chunk.y >= low_y && change.chunk.y <= high_y));
    });
}

}  // namespace

auto physics_system::capture_dormancy_(
    std::span<const entity> members
) -> std::expected<physics_dormancy_state, physics_dormancy_error> {
    std::vector<entity> sorted{members.begin(), members.end()};
    std::ranges::sort(sorted, [](entity left, entity right) { return left < right; });
    const auto included = [&](entity ent) {
        return std::binary_search(sorted.begin(), sorted.end(), ent);
    };
    physics_dormancy_state state;
    const auto& context = world_->system<world_grid_system>();
    const auto* grid    = context.grid();
    state.grid_epoch    = context.context_epoch();
    if (grid != nullptr && occupancy_epoch_ == context.context_epoch() && occupancy_seen_ &&
        *occupancy_seen_ <= grid->occupancy_serial()) {
        state.occupancy_serial = *occupancy_seen_;
    }
    const float32 units =
        grid != nullptr ? static_cast<float32>(grid->world_units_per_voxel()) : 1.0F;
    const float32 margin =
        units + solver_.tuning().contact_margin + 0.1F + physics::footing_reach_slack;
    std::vector<physics::body_id> found;
    const auto neighbors = [&](const spatial::aabb& bounds,
                               std::vector<physics_near_body>* descriptions) {
        found.clear();
        static_cast<void>(space_.overlap(
            nullptr, physics::upright_box(bounds.min, bounds.max), physics::every_layer, found
        ));
        for (const auto body : found) {
            if (included(owner_entity(space_.owner_of(body)))) {
                continue;
            }
            if (space_.motion_of(body) == physics::body_motion::loose && space_.is_asleep(body)) {
                state.wake_neighbors.push_back(body);
            }
            if (descriptions != nullptr) {
                const auto physical = space_.capture(body);
                if (!physical) {
                    return false;
                }
                descriptions->push_back({body, physical->description});
            }
        }
        if (descriptions != nullptr) {
            std::ranges::sort(
                *descriptions, [](const physics_near_body& left, const physics_near_body& right) {
                    return body_less(left.identity, right.identity);
                }
            );
        }
        return true;
    };
    state.primary.reserve(members.size());
    for (const entity ent : members) {
        physics_primary_state primary{.owner = ent};
        if (ent.index < resume_pending_.size() && resume_pending_[ent.index].owner == ent) {
            primary.pending = resume_pending_[ent.index];
        }
        const auto body = body_of(ent);
        if (space_.contains(body)) {
            if (owner_entity(space_.owner_of(body)) != ent) {
                return std::unexpected{physics_dormancy_error::malformed_body};
            }
            primary.physical = space_.capture(body);
            if (!primary.physical) {
                return std::unexpected{physics_dormancy_error::malformed_body};
            }
            const auto bounds = support_region(primary.physical->description.box, margin);
            if (!bounds) {
                return std::unexpected{physics_dormancy_error::malformed_body};
            }
            primary.support_bounds = *bounds;
            const bool sleeper =
                primary.physical->description.motion == physics::body_motion::loose &&
                primary.physical->asleep;
            if (!neighbors(*bounds, sleeper ? &primary.neighbors : nullptr)) {
                return std::unexpected{physics_dormancy_error::malformed_body};
            }
        }
        state.primary.push_back(std::move(primary));
        if (ent.index < simulation_groups_.size() && simulation_groups_[ent.index].owner == ent) {
            state.groups.push_back({ent, simulation_groups_[ent.index].frozen});
        }
    }
    for (const uint64 key : active_driven_) {
        const auto& held =
            driven_of_[static_cast<std::size_t>(key / most_driven_boxes)]
                      [static_cast<std::size_t>(key % most_driven_boxes)];
        const bool owner_inside   = included(held.owner);
        const bool carrier_inside = included(held.simulation_owner);
        if (owner_inside != carrier_inside) {
            return std::unexpected{physics_dormancy_error::external_owner};
        }
        if (!owner_inside) {
            continue;
        }
        const physics::body_state proposed{
            .description = {.box = held.proposed, .motion = physics::body_motion::driven}
        };
        if (!physics::valid_body_state(proposed)) {
            return std::unexpected{physics_dormancy_error::malformed_body};
        }
        physics_driven_state driven{
            .owner            = held.owner,
            .simulation_owner = held.simulation_owner,
            .slot             = static_cast<uint32>(key % most_driven_boxes),
            .last             = held.last,
            .proposed         = held.proposed,
            .layer            = held.layer,
            .seen             = held.seen,
            .active           = held.active,
            .suspended        = held.suspended,
        };
        if (space_.contains(held.body)) {
            driven.physical = space_.capture(held.body);
            if (!driven.physical ||
                owner_entity(driven.physical->description.owner) != held.owner) {
                return std::unexpected{physics_dormancy_error::malformed_body};
            }
            const auto bounds = support_region(driven.physical->description.box, margin);
            if (!bounds || !neighbors(*bounds, nullptr)) {
                return std::unexpected{physics_dormancy_error::malformed_body};
            }
        }
        state.driven.push_back(std::move(driven));
    }
    std::ranges::sort(state.wake_neighbors, body_less);
    state.wake_neighbors.erase(
        std::unique(state.wake_neighbors.begin(), state.wake_neighbors.end()),
        state.wake_neighbors.end()
    );
    return state;
}

auto physics_system::suspend_(
    const physics_dormancy_state& state
) -> void {
    for (const auto body : state.wake_neighbors) {
        if (space_.contains(body) && space_.motion_of(body) == physics::body_motion::loose &&
            space_.is_asleep(body)) {
            space_.wake(body);
        }
    }
    for (const auto& primary : state.primary) {
        drop_body_(primary.owner);
        if (primary.owner.index < resume_pending_.size() &&
            resume_pending_[primary.owner.index].owner == primary.owner) {
            resume_pending_[primary.owner.index] = {};
        }
    }
    std::vector<uint64> keys;
    keys.reserve(state.driven.size());
    for (const auto& driven : state.driven) {
        auto& held = driven_of_[driven.owner.index][driven.slot];
        if (space_.contains(held.body)) {
            space_.remove(held.body);
        }
        held = {};
        keys.push_back(static_cast<uint64>(driven.owner.index) * most_driven_boxes + driven.slot);
    }
    std::ranges::sort(keys);
    std::erase_if(active_driven_, [&](uint64 key) {
        return std::binary_search(keys.begin(), keys.end(), key);
    });
    for (const auto& group : state.groups) {
        simulation_groups_[group.owner.index] = {};
    }
}

auto physics_system::resume_(
    std::span<const entity> members, const physics_dormancy_state& state
) -> void {
    auto& reg = world_->registry();
    std::vector<entity> sorted{members.begin(), members.end()};
    std::ranges::sort(sorted, [](entity left, entity right) { return left < right; });
    const auto included = [&](entity ent) {
        return std::binary_search(sorted.begin(), sorted.end(), ent);
    };
    std::vector<physics::body_id> found;
    std::vector<physics_near_body> current;
    const auto context_changed = [&](const physics_primary_state& primary) {
        if (terrain_changed(world_->system<world_grid_system>(), state, primary.support_bounds)) {
            return true;
        }
        found.clear();
        current.clear();
        const auto& bounds = primary.support_bounds;
        static_cast<void>(space_.overlap(
            nullptr, physics::upright_box(bounds.min, bounds.max), physics::every_layer, found
        ));
        for (const auto body : found) {
            if (included(owner_entity(space_.owner_of(body)))) {
                continue;
            }
            const auto physical = space_.capture(body);
            if (!physical) {
                return true;
            }
            current.push_back({body, physical->description});
        }
        std::ranges::sort(
            current, [](const physics_near_body& left, const physics_near_body& right) {
                return body_less(left.identity, right.identity);
            }
        );
        if (current.size() != primary.neighbors.size()) {
            return true;
        }
        for (std::size_t index = 0; index < current.size(); ++index) {
            if (current[index].identity != primary.neighbors[index].identity ||
                !same_description(
                    current[index].description, primary.neighbors[index].description
                )) {
                return true;
            }
        }
        return false;
    };
    for (const auto& primary : state.primary) {
        const entity ent = primary.owner;
        if (primary.physical) {
            auto physical = *primary.physical;
            if (physical.description.motion == physics::body_motion::loose && physical.asleep &&
                context_changed(primary)) {
                physical.asleep        = false;
                physical.still_seconds = 0.0F;
                physical.supported     = false;
            }
            const auto body = space_.restore(physical);
            if (!body) {
                std::terminate();
            }
            if (bodies_of_.size() <= ent.index) {
                bodies_of_.resize(static_cast<std::size_t>(ent.index) + 1);
            }
            bodies_of_[ent.index] = *body;
        } else {
            const auto* pose     = reg.try_get<transform_component>(ent);
            const auto* collider = reg.try_get<collider_component>(ent);
            if (pose != nullptr && collider != nullptr) {
                if (const auto shape = shape_of_(*collider)) {
                    refit_body_(ent, pose->get_position(), *shape);
                    const auto body = body_of(ent);
                    if (const auto* loose = reg.try_get<loose_body_component>(ent);
                        loose != nullptr && space_.contains(body)) {
                        space_.set_spin(body, loose->spin);
                    }
                }
            }
        }
        if (reg.has<loose_body_component>(ent)) {
            if (resume_pending_.size() <= ent.index) {
                resume_pending_.resize(static_cast<std::size_t>(ent.index) + 1);
            }
            if (primary.pending) {
                resume_pending_[ent.index] = *primary.pending;
            } else {
                const auto body            = body_of(ent);
                resume_pending_[ent.index] = {
                    .owner      = ent,
                    .velocity   = space_.contains(body) ? space_.velocity_of(body) : vec3f{},
                    .spin       = space_.contains(body) ? space_.spin_of(body) : vec3f{},
                    .was_frozen = space_.contains(body) && space_.is_frozen(body),
                };
            }
        }
    }
    for (const auto& saved : state.groups) {
        if (simulation_groups_.size() <= saved.owner.index) {
            simulation_groups_.resize(static_cast<std::size_t>(saved.owner.index) + 1);
        }
        auto& group  = simulation_groups_[saved.owner.index];
        group        = {};
        group.owner  = saved.owner;
        group.frozen = saved.frozen;
    }
    std::vector<uint64> keys;
    keys.reserve(state.driven.size());
    for (const auto& saved : state.driven) {
        if (driven_of_.size() <= saved.owner.index) {
            driven_of_.resize(static_cast<std::size_t>(saved.owner.index) + 1);
        }
        auto& held            = driven_of_[saved.owner.index][saved.slot];
        held                  = {};
        held.owner            = saved.owner;
        held.simulation_owner = saved.simulation_owner;
        held.last             = saved.last;
        held.proposed         = saved.proposed;
        held.layer            = saved.layer;
        held.seen             = true;
        held.active           = saved.active;
        held.suspended        = saved.suspended;
        held.rebase_on_drive  = true;
        held.listed           = true;
        if (saved.physical) {
            auto physical     = *saved.physical;
            physical.velocity = {};
            physical.spin     = {};
            const auto body   = space_.restore(physical);
            if (!body) {
                std::terminate();
            }
            held.body = *body;
        }
        const uint64 key = static_cast<uint64>(saved.owner.index) * most_driven_boxes + saved.slot;
        keys.push_back(key);
        active_driven_.push_back(key);
    }
    gate_unit_(members, keys);
}

}  // namespace vw::ecs
