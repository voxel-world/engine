module vw.world;

import std;
import vw.core;

namespace vw::ecs {

namespace {

auto finite_bounds(
    const spatial::aabb& bounds
) -> bool {
    constexpr float64 low  = static_cast<float64>(std::numeric_limits<int32>::min()) + 1.0;
    constexpr float64 high = static_cast<float64>(std::numeric_limits<int32>::max()) - 1.0;
    for (uint32 axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(bounds.min[axis]) || !std::isfinite(bounds.max[axis]) ||
            bounds.min[axis] >= bounds.max[axis] || bounds.min[axis] < low ||
            bounds.max[axis] > high) {
            return false;
        }
    }
    return true;
}

auto finite_frame(
    const physics::oriented_box& box, const spatial::aabb& bounds
) -> bool {
    if (!finite_bounds(bounds)) {
        return false;
    }
    for (uint32 axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(box.half[axis]) || box.half[axis] <= 0.0F) {
            return false;
        }
        for (uint32 component = 0; component < 3; ++component) {
            if (!std::isfinite(box.axes[axis][component])) {
                return false;
            }
        }
    }
    return true;
}

auto finite_frame(
    const physics::oriented_box& box
) -> bool {
    return finite_frame(box, physics::bounds_of(box));
}

template <typename F>
auto measure_into(
    bool enabled, float32& sink, F&& body
) -> void {
    if (!enabled) {
        body();
        return;
    }

    using clock        = std::chrono::high_resolution_clock;
    const auto started = clock::now();
    body();
    sink += std::chrono::duration<float32>(clock::now() - started).count() * 1000.0F;
}

}  // namespace

physics_system::physics_system(
    world& w
)
    : world_(&w) {}

auto physics_system::set_gravity(
    float32 g
) -> void {
    gravity_ = g;
}

auto physics_system::get_gravity() const -> float32 {
    return gravity_;
}

auto physics_system::update(
    float32 delta_time
) -> void {
    if (!world_->system<world_grid_system>().grid()) {
        return;
    }

    stats_           = {};
    detailed_active_ = std::exchange(detailed_requested_, false);
    release_undriven_();
    step_seconds_ = delta_time;

    using clock           = std::chrono::high_resolution_clock;
    const auto step_start = clock::now();

    step(delta_time);
    ++stats_.step_count;

    stats_.step_ms = std::chrono::duration<float32>(clock::now() - step_start).count() * 1000.0f;
}

auto physics_system::get_stats() const -> const physics_stats& {
    return stats_;
}

auto physics_system::request_detailed_stats() -> void {
    detailed_requested_ = true;
}

auto physics_system::body_of(
    entity ent
) const -> physics::body_id {
    return ent.index < bodies_of_.size() ? bodies_of_[ent.index] : physics::body_id{};
}

auto physics_system::owner_entity(
    uint64 owner
) -> entity {
    return {
        .index      = static_cast<uint32>(owner & 0xFFFFFFFFULL),
        .generation = static_cast<uint32>(owner >> 32U)
    };
}

auto physics_system::refit_body_(
    entity ent, const vec3f& position, const body_shape& col
) -> void {
    auto& reg        = world_->registry();
    const vec3f half = col.extents * 0.5f;
    auto shape = physics::upright_box(position + col.offset - half, position + col.offset + half);
    const auto* placed = reg.try_get<spatial_component>(ent);
    const auto* moving = reg.try_get<rigid_body_component>(ent);
    const auto* loose  = moving != nullptr ? reg.try_get<loose_body_component>(ent) : nullptr;
    if (loose != nullptr || moving == nullptr) {
        if (const auto* turned = reg.try_get<transform_component>(ent)) {
            shape.axes   = physics::axes_of(turned->get_rotation());
            shape.center = position + shape.axes[0] * col.offset.x + shape.axes[1] * col.offset.y +
                shape.axes[2] * col.offset.z;
        }
    }
    if (!finite_bounds(physics::bounds_of(shape))) {
        drop_body_(ent);
        return;
    }
    const auto layer = static_cast<physics::layer_mask>(
        col.passable || placed == nullptr ? spatial_layer::none : placed->layer
    );
    if (bodies_of_.size() <= ent.index) {
        bodies_of_.resize(static_cast<std::size_t>(ent.index) + 1);
    }
    const bool walks = moving != nullptr && loose == nullptr && !col.passable &&
        reg.try_get<walker_gait_component>(ent) != nullptr;
    const auto motion = loose != nullptr ?
        physics::body_motion::loose :
        walks ?
        physics::body_motion::walker :
        moving != nullptr ?
        physics::body_motion::driven :
        physics::body_motion::fixed;
    const physics::body_matter matter{
        .mass = std::max(
            loose != nullptr      ? loose->mass :
                moving != nullptr ? moving->mass :
                                    1.0f,
            least_loose_mass
        ),
        .shoves = moving == nullptr || moving->shoving,
    };
    const auto collides_with = static_cast<physics::layer_mask>(col.collides_with);

    physics::body_id& body = bodies_of_[ent.index];
    if (!space_.contains(body) || owner_entity(space_.owner_of(body)) != ent) {
        body = space_.add({
            .box           = shape,
            .layer         = layer,
            .owner         = (static_cast<uint64>(ent.generation) << 32U) | ent.index,
            .motion        = motion,
            .matter        = matter,
            .collides_with = collides_with,
        });
        if (moving != nullptr) {
            space_.set_velocity(body, moving->velocity);
        }
        return;
    }
    space_.place(body, shape);
    space_.set_layer(body, layer);
    space_.set_motion(body, motion, matter, collides_with);
    if (physics::moves_itself(motion)) {
        space_.set_velocity(body, moving->velocity);
    }
}

auto physics_system::publish_driven_(
    driven_box& held, bool rebase
) -> void {
    if (!space_.contains(held.body)) {
        held.body = space_.add({
            .box    = held.proposed,
            .layer  = static_cast<physics::layer_mask>(held.layer),
            .owner  = (static_cast<uint64>(held.owner.generation) << 32U) | held.owner.index,
            .motion = physics::body_motion::driven,
        });
        rebase    = true;
    } else {
        space_.place(held.body, held.proposed);
        space_.set_layer(held.body, static_cast<physics::layer_mask>(held.layer));
    }
    space_.set_frozen(held.body, false);
    if (rebase || step_seconds_ <= 0.0F) {
        space_.set_velocity(held.body, {});
        space_.set_spin(held.body, {});
    } else {
        space_.set_velocity(held.body, (held.proposed.center - held.last.center) / step_seconds_);
        space_.set_spin(
            held.body, physics::spin_between(held.last.axes, held.proposed.axes, step_seconds_)
        );
    }
    held.last      = held.proposed;
    held.suspended = false;
}

auto physics_system::drive_box(
    entity owner,
    std::size_t slot,
    const physics::oriented_box& box,
    layer_mask layer,
    entity simulation_owner
) -> void {
    if (slot >= most_driven_boxes || !world_->registry().alive(owner)) {
        return;
    }
    if (!simulation_owner.is_valid()) {
        simulation_owner = owner;
    }
    if (driven_of_.size() <= owner.index) {
        driven_of_.resize(static_cast<std::size_t>(owner.index) + 1);
    }
    driven_box& held = driven_of_[owner.index][slot];
    if (held.owner != owner) {
        if (space_.contains(held.body)) {
            space_.remove(held.body);
        }
        const bool listed = held.listed;
        held              = {};
        held.listed       = listed;
        held.owner        = owner;
    }
    if (!world_->registry().alive(simulation_owner)) {
        if (space_.contains(held.body)) {
            space_.remove(held.body);
        }
        const bool listed = held.listed;
        held              = {};
        held.listed       = listed;
        return;
    }
    if (!held.listed) {
        active_driven_.push_back(static_cast<uint64>(owner.index) * most_driven_boxes + slot);
        held.listed = true;
    }
    if (held.simulation_owner != simulation_owner) {
        held.simulation_owner = simulation_owner;
        held.suspended        = true;
    }
    held.proposed        = box;
    held.layer           = layer;
    held.seen            = true;
    held.active          = true;
    const auto* state    = world_->registry().try_get<rigid_body_state_component>(simulation_owner);
    const auto* grid     = world_->system<world_grid_system>().grid();
    const float32 radius = math::length(box.half);
    const vec3f radial{radius, radius, radius};
    spatial::aabb wanted{box.center - radial, box.center + radial};
    if (space_.contains(held.body)) {
        const auto& prior        = space_.box_of(held.body);
        const float32 old_radius = math::length(prior.half);
        const vec3f old_radial{old_radius, old_radius, old_radius};
        wanted.min = math::min(wanted.min, prior.center - old_radial);
        wanted.max = math::max(wanted.max, prior.center + old_radial);
    }
    const float32 skin = grid != nullptr ?
        static_cast<float32>(grid->world_units_per_voxel()) + solver_.tuning().contact_margin +
            0.1F + physics::footing_reach_slack :
        0.0F;
    const vec3f padding{skin, skin, skin};
    wanted.min             = wanted.min - padding;
    wanted.max             = wanted.max + padding;
    const bool established = simulation_owner.index < simulation_groups_.size() &&
        simulation_groups_[simulation_owner.index].owner == simulation_owner &&
        simulation_groups_[simulation_owner.index].stamp != 0;
    const bool frozen = state != nullptr ?
        state->frozen :
        established && simulation_groups_[simulation_owner.index].frozen;
    if (!finite_frame(box) ||
        (grid != nullptr &&
         (frozen || !known_bounds_(wanted) || (!established && outside_zones_(wanted))))) {
        held.suspended = true;
        if (space_.contains(held.body)) {
            space_.set_frozen(held.body, true);
            space_.set_velocity(held.body, {});
            space_.set_spin(held.body, {});
        }
        return;
    }
    publish_driven_(held, held.suspended || held.rebase_on_drive);
    held.rebase_on_drive = false;
}

auto physics_system::release_undriven_() -> void {
    std::size_t index = 0;
    while (index < active_driven_.size()) {
        const uint64 key = active_driven_[index];
        auto& held =
            driven_of_[static_cast<std::size_t>(key / most_driven_boxes)]
                      [static_cast<std::size_t>(key % most_driven_boxes)];
        held.active = held.seen;
        if (!held.seen) {
            if (space_.contains(held.body)) {
                space_.remove(held.body);
            }
            held                  = {};
            active_driven_[index] = active_driven_.back();
            active_driven_.pop_back();
        } else {
            held.seen = false;
            ++index;
        }
    }
}

auto physics_system::push_around(
    const vec3f& centre, float32 radius, float32 speed
) -> void {
    const vec3f reach{radius, radius, radius};
    static_cast<void>(space_.overlap(
        nullptr,
        physics::upright_box(centre - reach, centre + reach),
        physics::every_layer,
        found_bodies_
    ));
    for (const physics::body_id near : found_bodies_) {
        if (space_.motion_of(near) != physics::body_motion::loose) {
            continue;
        }
        vec3f away        = space_.box_of(near).center - centre;
        const float32 far = math::length(away);
        if (far >= radius) {
            continue;
        }
        away                 = far > 1.0e-3f ? away / far : vec3f{0.0f, 1.0f, 0.0f};
        away                 = math::normalize(away + vec3f{0.0f, 0.5f, 0.0f});
        const entity owner   = owner_entity(space_.owner_of(near));
        const auto* loose    = world_->registry().try_get<loose_body_component>(owner);
        const float32 weight = loose != nullptr ? std::max(loose->mass, 1.0f) : 1.0f;
        const float32 gained = speed * (1.0f - far / radius) / std::sqrt(weight);
        space_.set_velocity(near, space_.velocity_of(near) + away * gained);
        space_.wake(near);
    }
}

// см. docs/architecture/world.md#мировая-сетка
auto physics_system::add_fixed_box(
    entity owner, const physics::oriented_box& box, physics::layer_mask layer
) -> physics::body_id {
    const auto body = space_.add({
        .box    = box,
        .layer  = layer,
        .owner  = (static_cast<uint64>(owner.generation) << 32U) | owner.index,
        .motion = physics::body_motion::fixed,
    });
    if (direct_fixed_slots_.size() <= body.index) {
        direct_fixed_slots_.resize(static_cast<std::size_t>(body.index) + 1, 0);
    }
    direct_fixed_.push_back({body, owner});
    direct_fixed_slots_[body.index] = static_cast<uint32>(direct_fixed_.size());
    return body;
}

auto physics_system::remove_fixed_box(
    physics::body_id body
) -> void {
    if (body.index < direct_fixed_slots_.size()) {
        const uint32 slot = direct_fixed_slots_[body.index];
        if (slot != 0 && direct_fixed_[slot - 1].body == body) {
            const auto moved                      = direct_fixed_.back();
            direct_fixed_[slot - 1]               = moved;
            direct_fixed_slots_[moved.body.index] = slot;
            direct_fixed_.pop_back();
            direct_fixed_slots_[body.index] = 0;
        }
    }
    if (space_.contains(body)) {
        space_.remove(body);
    }
}

auto physics_system::make_loose(
    entity ent, float32 mass
) -> void {
    world_->modify(ent).with(loose_body_component{.mass = std::max(mass, least_loose_mass)});
}

auto physics_system::set_spin(
    entity ent, const vec3f& spin
) -> void {
    if (auto* loose = world_->registry().try_get<loose_body_component>(ent)) {
        loose->spin = spin;
    }
}

auto physics_system::loose_motion_(
    entity ent,
    const rigid_body_component& body,
    const loose_body_component& loose,
    const loose_body_state_component& settled,
    bool was_frozen
) const -> loose_motion {
    const vec3f wanted = body.velocity + body.impulse;
    loose_motion motion{wanted, loose.spin};
    const auto held     = body_of(ent);
    const bool physical = space_.contains(held) && owner_entity(space_.owner_of(held)) == ent;
    const auto* pending =
        ent.index < resume_pending_.size() && resume_pending_[ent.index].owner == ent ?
        &resume_pending_[ent.index] :
        nullptr;
    if (pending != nullptr) {
        if (!pending->was_frozen && wanted == settled.written_velocity) {
            motion.velocity = pending->erased ? pending->velocity :
                physical                      ? space_.velocity_of(held) :
                                                wanted;
        }
        if (!pending->was_frozen && loose.spin == settled.written_spin) {
            motion.spin = pending->erased ? pending->spin :
                physical                  ? space_.spin_of(held) :
                                            loose.spin;
        }
    } else if (!was_frozen && physical) {
        if (wanted == settled.written_velocity) {
            motion.velocity = space_.velocity_of(held);
        }
        if (loose.spin == settled.written_spin) {
            motion.spin = space_.spin_of(held);
        }
    }
    return motion;
}

auto physics_system::prediction_(
    entity ent, const rigid_body_component& body, float32 dt
) const -> vec3f {
    vec3f velocity = body.velocity;
    if (world_->registry().try_get<loose_body_component>(ent) == nullptr) {
        velocity.y += gravity_ * body.gravity_scale * dt;
        if (const auto* intent = world_->registry().try_get<movement_intent_component>(ent)) {
            if ((intent->wish_axes & axis_flag::x) != 0) {
                velocity.x = intent->wish_velocity.x;
            }
            if ((intent->wish_axes & axis_flag::y) != 0) {
                velocity.y = intent->wish_velocity.y;
            }
            if ((intent->wish_axes & axis_flag::z) != 0) {
                velocity.z = intent->wish_velocity.z;
            }
        }
    } else {
        velocity.y += gravity_ * dt;
    }
    return velocity + body.impulse;
}

auto physics_system::query_skin_(
    entity ent, const vec3f& velocity, float32 dt
) -> float32 {
    const auto* grid    = world_->system<world_grid_system>().grid();
    const float32 units = static_cast<float32>(grid->world_units_per_voxel());
    const auto& tuning  = solver_.tuning();
    float32 skin        = units + tuning.contact_margin +
        std::max(0.1F, std::min(math::length(velocity) * dt, tuning.lookahead_reach)) +
        physics::footing_reach_slack;
    if (const auto* walker = world_->registry().try_get<walker_gait_component>(ent)) {
        skin += std::max(walker->gait.lead_voxels, 0.0F) * units;
    }
    return skin;
}

auto physics_system::known_bounds_(
    const spatial::aabb& bounds, std::optional<known_range>* cache
) const -> bool {
    const auto* grid = world_->system<world_grid_system>().grid();
    if (grid == nullptr || !finite_bounds(bounds)) {
        return false;
    }
    const float64 units  = static_cast<float64>(grid->world_units_per_voxel()) * chunk::size;
    const float64 low_x  = std::floor(static_cast<float64>(bounds.min.x) / units);
    const float64 low_z  = std::floor(static_cast<float64>(bounds.min.z) / units);
    const float64 high_x = std::ceil(static_cast<float64>(bounds.max.x) / units) - 1.0;
    const float64 high_z = std::ceil(static_cast<float64>(bounds.max.z) / units) - 1.0;
    const std::array<int64, 4> columns{
        static_cast<int64>(low_x),
        static_cast<int64>(low_z),
        static_cast<int64>(high_x),
        static_cast<int64>(high_z)
    };
    if (cache != nullptr && cache->has_value() && cache->value().columns == columns) {
        return cache->value().known;
    }
    for (int64 x = columns[0]; x <= columns[2]; ++x) {
        for (int64 z = columns[1]; z <= columns[3]; ++z) {
            if (!grid->has_column({static_cast<int32>(x), static_cast<int32>(z)})) {
                if (cache != nullptr) {
                    *cache = known_range{columns, false};
                }
                return false;
            }
        }
    }
    if (cache != nullptr) {
        *cache = known_range{columns, true};
    }
    return true;
}

auto physics_system::outside_zones_(
    const spatial::aabb& bounds
) const -> bool {
    if (viewers_.empty()) {
        return false;
    }
    const auto* grid    = world_->system<world_grid_system>().grid();
    const float64 units = static_cast<float64>(grid->world_units_per_voxel()) * chunk::size;
    for (std::size_t index = 0; index < viewers_.size(); ++index) {
        const auto viewer    = viewers_[index];
        const float64 reach  = viewer_reach_[index];
        const float64 low_x  = (static_cast<float64>(viewer.x) - reach) * units;
        const float64 low_z  = (static_cast<float64>(viewer.z) - reach) * units;
        const float64 high_x = (static_cast<float64>(viewer.x) + reach + 1.0) * units;
        const float64 high_z = (static_cast<float64>(viewer.z) + reach + 1.0) * units;
        if (bounds.max.x > low_x && bounds.min.x < high_x && bounds.max.z > low_z &&
            bounds.min.z < high_z) {
            return false;
        }
    }
    return true;
}

auto physics_system::simulation_group_(
    entity owner
) -> simulation_group& {
    if (simulation_groups_.size() <= owner.index) {
        simulation_groups_.resize(static_cast<std::size_t>(owner.index) + 1);
    }
    auto& group = simulation_groups_[owner.index];
    if (group.owner != owner) {
        group       = {};
        group.owner = owner;
    }
    if (group.stamp != simulation_stamp_) {
        group.stamp       = simulation_stamp_;
        group.was_frozen  = group.frozen;
        group.has_bounds  = false;
        group.inside_zone = false;
        group.valid       = true;
        group.angular     = false;
        group.travel      = {};
        group.skin        = 0.0F;
        simulation_owners_.push_back(owner);
    }
    return group;
}

auto physics_system::include_frame_(
    simulation_group& group, const physics::oriented_box& box, bool spherical
) -> void {
    spatial::aabb bounds = physics::bounds_of(box);
    if (!finite_frame(box, bounds)) {
        group.valid = false;
        return;
    }
    if (spherical) {
        const float32 radius = math::length(box.half);
        const vec3f half{radius, radius, radius};
        bounds = {box.center - half, box.center + half};
    }
    if (group.angular) {
        const float32 radius = math::length(box.center - group.centre) + math::length(box.half);
        const vec3f half{radius, radius, radius};
        bounds = {group.centre - half, group.centre + half};
    }
    const vec3f padding{group.skin, group.skin, group.skin};
    bounds.min = math::min(bounds.min, bounds.min + group.travel) - padding;
    bounds.max = math::max(bounds.max, bounds.max + group.travel) + padding;
    if (!finite_bounds(bounds)) {
        group.valid = false;
        return;
    }
    group.inside_zone |= !outside_zones_(bounds);
    if (!group.has_bounds) {
        group.bounds     = bounds;
        group.has_bounds = true;
    } else {
        group.bounds.min = math::min(group.bounds.min, bounds.min);
        group.bounds.max = math::max(group.bounds.max, bounds.max);
    }
}

auto physics_system::include_primary_(
    entity ent, const rigid_body_component& body, const transform_component& pose, float32 dt
) -> void {
    auto& reg           = world_->registry();
    const auto held     = body_of(ent);
    auto& group         = simulation_group_(ent);
    const auto* loose   = reg.try_get<loose_body_component>(ent);
    const auto* settled = loose != nullptr ? reg.try_get<loose_body_state_component>(ent) : nullptr;
    vec3f velocity;
    vec3f spin = loose != nullptr ? loose->spin : vec3f{};
    if (loose != nullptr && settled != nullptr) {
        const auto motion = loose_motion_(ent, body, *loose, *settled, group.was_frozen);
        velocity          = motion.velocity;
        velocity.y += gravity_ * dt;
        spin = motion.spin;
    } else {
        velocity = prediction_(ent, body, dt);
    }
    group.travel = velocity * dt;
    for (uint32 axis = 0; axis < 3; ++axis) {
        group.valid &= std::isfinite(group.travel[axis]);
    }
    group.skin          = query_skin_(ent, velocity, dt);
    const bool physical = space_.contains(held) && owner_entity(space_.owner_of(held)) == ent;
    group.centre        = physical ? space_.box_of(held).center : pose.get_position();
    if (loose != nullptr) {
        for (uint32 axis = 0; axis < 3; ++axis) {
            group.valid &= std::isfinite(spin[axis]);
        }
    }
    group.angular = loose != nullptr && math::dot(spin, spin) > 0.0F;
    if (physical) {
        include_frame_(group, space_.box_of(held), group.angular);
    } else if (body_shape_of_(ent)) {
        group.valid = false;
    } else {
        include_frame_(
            group,
            physics::upright_box(
                group.centre - vec3f{0.01F, 0.01F, 0.01F}, group.centre + vec3f{0.01F, 0.01F, 0.01F}
            ),
            false
        );
    }
}

auto physics_system::include_driven_(
    driven_box& held
) -> void {
    auto& group = simulation_group_(held.simulation_owner);
    if (group.skin == 0.0F) {
        group.skin = query_skin_(held.simulation_owner, {}, 0.0F);
    }
    if (space_.contains(held.body)) {
        include_frame_(group, space_.box_of(held.body), true);
    }
    include_frame_(group, held.proposed, true);
}

auto physics_system::gate_simulation_() -> void {
    ++simulation_stamp_;
    simulation_owners_.clear();
    auto& reg = world_->registry();
    reg.for_each<rigid_body_component, rigid_body_state_component, transform_component>(
        [&](entity ent,
            const rigid_body_component& body,
            rigid_body_state_component&,
            const transform_component& pose) { include_primary_(ent, body, pose, step_seconds_); }
    );
    for (const uint64 key : active_driven_) {
        auto& held =
            driven_of_[static_cast<std::size_t>(key / most_driven_boxes)]
                      [static_cast<std::size_t>(key % most_driven_boxes)];
        if (!held.active) {
            continue;
        }
        if (!reg.alive(held.owner) || !reg.alive(held.simulation_owner)) {
            if (space_.contains(held.body)) {
                space_.remove(held.body);
            }
            const bool listed = held.listed;
            held              = {};
            held.listed       = listed;
            continue;
        }
        include_driven_(held);
    }
    finish_groups_(active_driven_, true);
}

auto physics_system::gate_unit_(
    std::span<const entity> members, std::span<const uint64> driven
) -> void {
    if (world_->system<world_grid_system>().grid() == nullptr) {
        return;
    }
    refresh_viewers_();
    ++simulation_stamp_;
    simulation_owners_.clear();
    auto& reg        = world_->registry();
    const float32 dt = step_seconds_ > 0.0F ? step_seconds_ : fixed_dt;
    for (const entity ent : members) {
        const auto* body = reg.try_get<rigid_body_component>(ent);
        const auto* pose = reg.try_get<transform_component>(ent);
        if (body != nullptr && pose != nullptr && reg.has<rigid_body_state_component>(ent)) {
            include_primary_(ent, *body, *pose, dt);
            if (const auto shape = body_shape_of_(ent)) {
                const vec3f half   = shape->extents * 0.5F;
                const vec3f center = pose->get_position() + shape->offset;
                auto logical       = physics::upright_box(center - half, center + half);
                if (reg.has<loose_body_component>(ent)) {
                    logical.axes   = physics::axes_of(pose->get_rotation());
                    logical.center = pose->get_position() + logical.axes[0] * shape->offset.x +
                        logical.axes[1] * shape->offset.y + logical.axes[2] * shape->offset.z;
                }
                auto& group = simulation_groups_[ent.index];
                include_frame_(group, logical, group.angular);
            }
        }
    }
    for (const uint64 key : driven) {
        auto& held =
            driven_of_[static_cast<std::size_t>(key / most_driven_boxes)]
                      [static_cast<std::size_t>(key % most_driven_boxes)];
        include_driven_(held);
    }
    finish_groups_(driven, false);
}

auto physics_system::finish_groups_(
    std::span<const uint64> driven, bool publish_proposals
) -> void {
    auto& reg = world_->registry();
    std::optional<known_range> known;
    for (const entity owner : simulation_owners_) {
        auto& group  = simulation_groups_[owner.index];
        group.frozen = !group.valid || !group.has_bounds || !known_bounds_(group.bounds, &known) ||
            !group.inside_zone;
        if (auto* state = reg.try_get<rigid_body_state_component>(owner)) {
            state->frozen = group.frozen;
        }
        const auto body = body_of(owner);
        if (space_.contains(body) && owner_entity(space_.owner_of(body)) == owner) {
            space_.set_frozen(body, group.frozen);
            if (group.frozen) {
                if (owner.index < resume_pending_.size() &&
                    resume_pending_[owner.index].owner == owner) {
                    resume_pending_[owner.index].erased = true;
                }
                space_.set_velocity(body, {});
                space_.set_spin(body, {});
            }
        }
    }
    for (const uint64 key : driven) {
        auto& held =
            driven_of_[static_cast<std::size_t>(key / most_driven_boxes)]
                      [static_cast<std::size_t>(key % most_driven_boxes)];
        if (!held.active || !held.simulation_owner.is_valid()) {
            continue;
        }
        if (held.simulation_owner.index >= simulation_groups_.size() ||
            simulation_groups_[held.simulation_owner.index].owner != held.simulation_owner ||
            simulation_groups_[held.simulation_owner.index].stamp != simulation_stamp_) {
            if (space_.contains(held.body)) {
                space_.remove(held.body);
            }
            const bool listed = held.listed;
            held              = {};
            held.listed       = listed;
            continue;
        }
        const auto& group = simulation_groups_[held.simulation_owner.index];
        if (group.frozen) {
            held.suspended = true;
            if (space_.contains(held.body)) {
                space_.set_frozen(held.body, true);
                space_.set_velocity(held.body, {});
                space_.set_spin(held.body, {});
            }
        } else if (!publish_proposals) {
            if (space_.contains(held.body)) {
                space_.set_frozen(held.body, false);
            }
        } else if (held.suspended || group.was_frozen || !space_.contains(held.body)) {
            publish_driven_(held, true);
            held.rebase_on_drive = true;
        }
    }
}

auto physics_system::wake_under_edits_() -> void {
    const auto& context = world_->system<world_grid_system>();
    const auto* grid    = context.grid();
    const auto seen     = std::exchange(occupancy_seen_, grid->occupancy_serial());
    if (occupancy_epoch_ != context.context_epoch()) {
        occupancy_epoch_ = context.context_epoch();
        for (const auto held : loose_bodies_) {
            if (!space_.is_frozen(held)) {
                space_.wake(held);
            }
        }
        return;
    }
    if (!seen || *seen == *occupancy_seen_ || loose_bodies_.empty()) {
        return;
    }

    const auto changes = grid->occupancy_changes_since(*seen);
    if (!changes) {
        for (const physics::body_id held : loose_bodies_) {
            if (!space_.is_frozen(held)) {
                space_.wake(held);
            }
        }
        return;
    }

    const auto chunk_less = [](const vec3i& a, const vec3i& b) {
        return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
    };
    edited_chunks_.clear();
    edited_columns_.clear();
    for (const occupancy_change& change : *changes) {
        if (change.whole_column) {
            edited_columns_.push_back({change.chunk.x, change.chunk.z});
        } else {
            edited_chunks_.push_back(change.chunk);
        }
    }
    std::ranges::sort(edited_chunks_, chunk_less);
    const auto column_less = [](const vec2i& a, const vec2i& b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    };
    std::ranges::sort(edited_columns_, column_less);

    const auto chunk_at = [grid](const vec3f& at) {
        return grid->world_to_chunk_coord({
            static_cast<int32>(std::floor(at.x)),
            static_cast<int32>(std::floor(at.y)),
            static_cast<int32>(std::floor(at.z)),
        });
    };
    const auto edited = [&](const vec3i& low, const vec3i& high) {
        for (int32 z = low.z; z <= high.z; ++z) {
            for (int32 x = low.x; x <= high.x; ++x) {
                if (std::ranges::binary_search(edited_columns_, vec2i{x, z}, column_less)) {
                    return true;
                }
            }
        }
        for (int32 y = low.y; y <= high.y; ++y) {
            for (int32 z = low.z; z <= high.z; ++z) {
                for (int32 x = low.x; x <= high.x; ++x) {
                    if (std::ranges::binary_search(edited_chunks_, vec3i{x, y, z}, chunk_less)) {
                        return true;
                    }
                }
            }
        }
        return false;
    };

    const vec3f margin{1.0f, 1.0f, 1.0f};
    for (const physics::body_id held : loose_bodies_) {
        if (space_.is_frozen(held)) {
            continue;
        }
        const spatial::aabb bounds = physics::bounds_of(space_.box_of(held));
        if (edited(chunk_at(bounds.min - margin), chunk_at(bounds.max + margin))) {
            space_.wake(held);
        }
    }
}

auto physics_system::is_walker_(
    entity ent
) const -> bool {
    const physics::body_id body = body_of(ent);
    return space_.contains(body) && space_.motion_of(body) == physics::body_motion::walker;
}

auto physics_system::settle_walkers_() -> void {
    world_->registry()
        .for_each<
            walker_gait_component,
            rigid_body_component,
            rigid_body_state_component,
            transform_component,
            collider_component>(
            [&](entity ent,
                const walker_gait_component&,
                rigid_body_component& rb,
                rigid_body_state_component& contact,
                const transform_component& placed,
                const collider_component& collider) {
                const auto shape = shape_of_(collider);
                if (!shape || !is_walker_(ent) || contact.frozen) {
                    return;
                }
                const body_shape& col       = *shape;
                const physics::body_id body = body_of(ent);
                const vec3f now             = space_.box_of(body).center - col.offset;
                rb.velocity                 = space_.velocity_of(body);
                if (now != placed.get_position()) {
                    contact.stepped_to = now;
                    world_->edit<ecs::transform_component>(ent).set_position(now);
                }
            }
        );
}

auto physics_system::remove_subtree_(
    entity ent
) -> void {
    subtree_.clear();
    subtree_.push_back(ent);
    for (std::size_t index = 0; index < subtree_.size(); ++index) {
        if (const auto* links = world_->registry().try_get<hierarchy_component>(subtree_[index])) {
            subtree_.insert(subtree_.end(), links->children.begin(), links->children.end());
        }
    }
    for (auto it = subtree_.rbegin(); it != subtree_.rend(); ++it) {
        if (world_->registry().alive(*it)) {
            world_->destroy(*it);
        }
    }
}

auto physics_system::settle_loose_() -> void {
    auto& reg        = world_->registry();
    const auto* grid = world_->system<world_grid_system>().grid();
    fallen_.clear();
    reg.for_each<
        loose_body_component,
        loose_body_state_component,
        rigid_body_component,
        rigid_body_state_component,
        transform_component,
        collider_component>(
        [&](entity ent,
            loose_body_component& loose,
            loose_body_state_component& settled,
            rigid_body_component& rb,
            rigid_body_state_component& contact,
            transform_component& placed,
            const collider_component& collider) {
            const physics::body_id body = body_of(ent);
            const auto shape            = shape_of_(collider);
            if (!shape || !space_.contains(body) || contact.frozen) {
                return;
            }
            const body_shape& col            = *shape;
            const physics::oriented_box& box = space_.box_of(body);
            const vec3f was                  = placed.get_position();
            const vec3f now = box.center - box.axes[0] * col.offset.x - box.axes[1] * col.offset.y -
                box.axes[2] * col.offset.z;
            contact.stepped_from     = was;
            contact.stepped_to       = now;
            rb.velocity              = space_.velocity_of(body);
            contact.grounded         = space_.is_supported(body);
            settled.written_velocity = rb.velocity;
            loose.spin               = space_.spin_of(body);
            settled.written_spin     = loose.spin;
            settled.asleep           = space_.is_asleep(body);
            const quat turned        = physics::orientation_of(box.axes);
            if (now != was || !math::approx_equal(turned, placed.get_rotation())) {
                world_->edit<ecs::transform_component>(ent).set_position(now);
                world_->edit<ecs::transform_component>(ent).set_rotation(turned);
            }

            const vec3i chunk = grid->world_to_chunk_coord(
                {static_cast<int32>(std::floor(now.x)), 0, static_cast<int32>(std::floor(now.z))}
            );
            const auto levels = grid->column_levels({chunk.x, chunk.z});
            if (levels.empty()) {
                return;
            }
            const int32 lowest = *std::ranges::min_element(levels);
            if (now.y < static_cast<float32>(grid->chunk_to_world_coord({0, lowest, 0}).y)) {
                fallen_.push_back(ent);
            }
        }
    );
    for (const entity ent : fallen_) {
        remove_subtree_(ent);
    }
}

auto physics_system::drop_body_(
    entity ent
) -> void {
    if (ent.index >= bodies_of_.size()) {
        return;
    }
    physics::body_id& body = bodies_of_[ent.index];
    if (space_.contains(body) && owner_entity(space_.owner_of(body)) == ent) {
        space_.remove(body);
    }
    body = {};
}

auto physics_system::refresh_viewers_() -> void {
    viewers_.clear();
    viewer_reach_.clear();
    world_->registry().for_each<world_view_component>(
        [&](entity ent, const world_view_component& view) {
            const auto* placed = world_->registry().try_get<viewer_chunk_component>(ent);
            viewers_.push_back(placed != nullptr ? placed->chunk_coord : vec3i{0, 0, 0});
            viewer_reach_.push_back(
                std::min(
                    simulation_columns, std::max(static_cast<int32>(view.view_distance) - 1, 0)
                )
            );
        }
    );
}

auto physics_system::sync_bodies_() -> void {
    refresh_viewers_();

    auto& reg = world_->registry();
    reg.for_each<collider_component, transform_component>(
        [&](entity ent, const collider_component& collider, const transform_component& placed) {
            if (reg.try_get<fixture_component>(ent) != nullptr) {
                drop_body_(ent);
            } else if (const auto shape = shape_of_(collider)) {
                refit_body_(ent, placed.get_position(), *shape);
            } else {
                drop_body_(ent);
            }
        }
    );
    gate_simulation_();
    loose_bodies_.clear();
    reg.for_each<
        loose_body_component,
        loose_body_state_component,
        rigid_body_component,
        rigid_body_state_component,
        transform_component>(
        [&](entity ent,
            loose_body_component& loose,
            loose_body_state_component& settled,
            rigid_body_component& rb,
            rigid_body_state_component& contact,
            const transform_component&) {
            const physics::body_id body = body_of(ent);
            if (!space_.contains(body)) {
                return;
            }
            if (space_.motion_of(body) == physics::body_motion::loose) {
                loose_bodies_.push_back(body);
            }
            if (contact.frozen) {
                return;
            }
            const auto* resuming =
                ent.index < resume_pending_.size() && resume_pending_[ent.index].owner == ent ?
                &resume_pending_[ent.index] :
                nullptr;
            const auto& group  = simulation_groups_[ent.index];
            const vec3f wanted = rb.velocity + rb.impulse;
            const auto motion  = loose_motion_(ent, rb, loose, settled, group.was_frozen);
            rb.impulse         = {0.0f, 0.0f, 0.0f};
            if (resuming || group.was_frozen || wanted != settled.written_velocity) {
                space_.set_velocity(body, motion.velocity);
                if (wanted != settled.written_velocity) {
                    space_.wake(body);
                }
                settled.written_velocity = wanted;
            }
            if (resuming || group.was_frozen || loose.spin != settled.written_spin) {
                space_.set_spin(body, motion.spin);
                if (loose.spin != settled.written_spin) {
                    space_.wake(body);
                }
                settled.written_spin = loose.spin;
            }
            if (resuming) {
                resume_pending_[ent.index] = {};
            }
        }
    );
    wake_under_edits_();
}

auto physics_system::gather_bodies_(
    const spatial::aabb& bounds, layer_mask layers
) -> void {
    entity_query_cache_.clear();
    static_cast<void>(space_.overlap(
        nullptr,
        physics::upright_box(bounds.min, bounds.max),
        static_cast<physics::layer_mask>(layers),
        found_bodies_
    ));
    for (const physics::body_id body : found_bodies_) {
        entity_query_cache_.push_back(owner_entity(space_.owner_of(body)));
    }
}

auto physics_system::step(
    float32 dt
) -> void {
    constexpr float32 impulse_epsilon = 0.01f;

    sync_bodies_();
    auto& reg = world_->registry();
    for (auto [ent, rb, contact, tc] :
         reg.view<rigid_body_component, rigid_body_state_component, transform_component>()) {
        if (reg.try_get<loose_body_component>(ent) != nullptr) {
            continue;
        }
        auto position = tc.get_position();

        contact.stepped_from = position;
        contact.stepped_to   = position;
        if (contact.frozen) {
            continue;
        }

        rb.velocity.y += gravity_ * rb.gravity_scale * dt;

        if (auto* mi_ptr = reg.try_get<movement_intent_component>(ent)) {
            auto& mi  = *mi_ptr;
            auto axes = mi.wish_axes;

            if (axes & axis_flag::x) {
                rb.velocity.x = mi.wish_velocity.x;
            }
            if (axes & axis_flag::y) {
                rb.velocity.y = mi.wish_velocity.y;
                mi.wish_axes  = static_cast<axis_flags>(axes & ~axis_flag::y);
            }
            if (axes & axis_flag::z) {
                rb.velocity.z = mi.wish_velocity.z;
            }
        }

        rb.velocity = rb.velocity + rb.impulse;

        auto decay = 1.0f - rb.drag * dt;
        if (decay < 0.0f) {
            decay = 0.0f;
        }
        rb.impulse = rb.impulse * decay;
        if (math::dot(rb.impulse, rb.impulse) < impulse_epsilon * impulse_epsilon) {
            rb.impulse = {0.0f, 0.0f, 0.0f};
        }

        auto new_position = position + rb.velocity * dt;

        if (const auto shape = body_shape_of_(ent)) {
            const body_shape& col = *shape;
            auto half             = col.extents * 0.5f;

            contact.frozen     = false;
            contact.ride_probe = {};

            const grid_voxels ground{*world_->system<world_grid_system>().grid()};
            if (const auto* rider = reg.try_get<walker_gait_component>(ent);
                rider != nullptr && rider->gait.leg_voxels > 0.0f) {
                physics::walker_state state{
                    .position = position, .velocity = rb.velocity, .riding = contact.grounded
                };
                measure_into(detailed_active_, stats_.voxel_collision_ms, [&] {
                    contact.ride_probe = physics::walk(
                        ground,
                        physics::walker_box{.extents = col.extents, .offset = col.offset},
                        rider->gait,
                        state,
                        dt
                    );
                });
                new_position     = state.position;
                rb.velocity      = state.velocity;
                contact.grounded = state.riding ||
                    (rb.velocity.y <= 0.0f && rests_on_body_(ent, new_position, half, col.offset));
                contact.stepped_to = new_position;
                world_->edit<ecs::transform_component>(ent).set_position(new_position);
                refit_body_(ent, new_position, col);
                continue;
            }
            const auto substeps = std::max(
                1,
                static_cast<int32>(std::ceil(
                    math::length(rb.velocity * dt) /
                    (ground.cell_units() * physics::max_substep_voxels)
                ))
            );
            const float32 sub_dt = dt / static_cast<float32>(substeps);

            new_position     = position;
            contact.grounded = false;
            for (int32 sub = 0; sub < substeps; ++sub) {
                new_position = new_position + (rb.velocity * sub_dt);

                physics::box_slide slid{};
                measure_into(detailed_active_, stats_.voxel_collision_ms, [&] {
                    slid = physics::slide_box(ground, new_position + col.offset, half, rb.velocity);
                });

                new_position     = slid.centre - col.offset;
                contact.grounded = contact.grounded || slid.grounded;
            }
            if (!contact.grounded && rb.velocity.y <= 0.0f) {
                contact.grounded = rests_on_body_(ent, new_position, half, col.offset);
            }
            // см. docs/architecture/world.md#мировая-сетка
            if (contact.grounded && rb.ground_friction > 0.0f) {
                const float32 speed =
                    std::sqrt((rb.velocity.x * rb.velocity.x) + (rb.velocity.z * rb.velocity.z));
                const float32 kept =
                    speed > 0.0f ? std::max(speed - (rb.ground_friction * dt), 0.0f) / speed : 0.0f;
                rb.velocity.x *= kept;
                rb.velocity.z *= kept;
            }
        }

        contact.stepped_to = new_position;
        world_->edit<ecs::transform_component>(ent).set_position(new_position);
        if (const auto shape = body_shape_of_(ent)) {
            refit_body_(ent, new_position, *shape);
        }
    }

    const grid_voxels voxels{*world_->system<world_grid_system>().grid()};
    solver_.part_walkers(space_, &voxels);
    settle_walkers_();
    solver_.step(space_, &voxels, dt, {0.0f, gravity_, 0.0f});
    settle_loose_();
}

auto physics_system::rests_on_body_(
    entity ent, const vec3f& position, const vec3f& half_extents, const vec3f& offset
) -> bool {
    constexpr float32 skin = 1.0f;
    const vec3f center     = position + offset;
    const float32 feet     = center.y - half_extents.y;
    const auto* own        = world_->registry().try_get<collider_component>(ent);
    gather_bodies_(
        spatial::aabb{
            {center.x - half_extents.x, feet - skin, center.z - half_extents.z},
            {center.x + half_extents.x, feet + skin, center.z + half_extents.z},
        },
        own != nullptr ? own->collides_with : spatial_layer::character
    );

    for (std::size_t index = 0; index < entity_query_cache_.size(); ++index) {
        if (entity_query_cache_[index] == ent) {
            continue;
        }
        const auto met = met_box_of_(found_bodies_[index]);
        if (!met) {
            continue;
        }
        const vec3f their_half   = met->half;
        const vec3f their_center = met->center;
        const bool under_feet    = std::abs(their_center.y + their_half.y - feet) <= skin;
        const bool beneath = std::abs(their_center.x - center.x) < their_half.x + half_extents.x &&
            std::abs(their_center.z - center.z) < their_half.z + half_extents.z;
        if (under_feet && beneath) {
            return true;
        }
    }
    return false;
}

template <typename C>
    requires(std::same_as<C, rigid_body_component> || std::same_as<C, loose_body_component>)
auto physics_system::on_add(
    entity e
) -> void {
    if constexpr (std::same_as<C, rigid_body_component>) {
        world_->registry().add(e, rigid_body_state_component{});
    } else {
        world_->registry().add(e, loose_body_state_component{});
    }
}

template <typename C>
    requires(std::same_as<C, rigid_body_component> || std::same_as<C, loose_body_component>)
auto physics_system::on_remove(
    entity e
) -> void {
    if constexpr (std::same_as<C, rigid_body_component>) {
        world_->registry().remove<rigid_body_state_component>(e);
    } else {
        world_->registry().remove<loose_body_state_component>(e);
    }
}

template void physics_system::on_add<rigid_body_component>(entity);
template void physics_system::on_add<loose_body_component>(entity);
template void physics_system::on_remove<rigid_body_component>(entity);
template void physics_system::on_remove<loose_body_component>(entity);

auto physics_system::shape_of_(
    const collider_component& collider
) -> std::optional<body_shape> {
    const collider_box* body = collider.body();
    if (body == nullptr) {
        return std::nullopt;
    }
    return body_shape{
        .extents       = body->size,
        .offset        = body->position,
        .passable      = collider.passable,
        .collides_with = collider.collides_with,
    };
}

auto physics_system::body_shape_of_(
    entity ent
) const -> std::optional<body_shape> {
    const auto* collider = world_->registry().try_get<collider_component>(ent);
    return collider != nullptr ? shape_of_(*collider) : std::nullopt;
}

auto physics_system::met_box_of_(
    physics::body_id body
) const -> std::optional<met_box> {
    if (space_.motion_of(body) == physics::body_motion::fixed) {
        const spatial::aabb bounds = physics::bounds_of(space_.box_of(body));
        return met_box{
            .center = (bounds.min + bounds.max) * 0.5f, .half = (bounds.max - bounds.min) * 0.5f
        };
    }
    const entity owner = owner_entity(space_.owner_of(body));
    const auto shape   = body_shape_of_(owner);
    const auto* placed = world_->registry().try_get<transform_component>(owner);
    if (!shape || placed == nullptr || shape->passable) {
        return std::nullopt;
    }
    return met_box{.center = placed->get_position() + shape->offset, .half = shape->extents * 0.5f};
}

}  // namespace vw::ecs
