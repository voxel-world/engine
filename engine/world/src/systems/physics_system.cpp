module vw.world;

import std;
import vw.core;

namespace vw::ecs {

namespace {

template <typename F>
auto measure_into(bool enabled, float32& sink, F&& body) -> void {
    if (!enabled) {
        body();
        return;
    }

    using clock = std::chrono::high_resolution_clock;
    const auto started = clock::now();
    body();
    sink += std::chrono::duration<float32>(clock::now() - started).count() * 1000.0F;
}

class solid_in_grid final {
public:
    explicit solid_in_grid(world_grid& grid) : grid_{&grid}, units_{grid.world_units_per_voxel()} {}

    [[nodiscard]] auto operator()(int32 vx, int32 vy, int32 vz) const -> bool {
        const vec3i at{vx * units_, vy * units_, vz * units_};

        const auto coord = grid_->world_to_chunk_coord(at);
        if (coord != cached_coord_) {
            cached_coord_ = coord;
            cached_chunk_ = grid_->get_chunk(coord);
        }
        return cached_chunk_ != nullptr &&
               !cached_chunk_->get_voxel(grid_->world_to_local_coord(at) / units_).is_empty();
    }

private:
    world_grid* grid_;
    int32 units_;
    mutable vec3i cached_coord_{std::numeric_limits<int32>::min(), 0, 0};
    mutable chunk* cached_chunk_ = nullptr;
};

}  // namespace

physics_system::physics_system(world& w)
    : world_(&w) {}

auto physics_system::set_gravity(float32 g) -> void {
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
    frame_seconds_ = delta_time;

    clock_.advance(delta_time);

    using clock = std::chrono::high_resolution_clock;
    const auto step_start = clock::now();

    while (clock_.owes_step()) {
        static_cast<void>(clock_.take_step());
        step(fixed_dt);
        ++stats_.step_count;
    }

    show_between_steps_(delta_time);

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
    return {.index = static_cast<uint32>(owner & 0xFFFFFFFFULL), .generation = static_cast<uint32>(owner >> 32U)};
}

// см. docs/physics-plan.md#1-запросы
auto physics_system::refit_body_(
    entity ent, const vec3f& position, const body_shape& col
) -> void {
    auto& reg           = world_->registry();
    const vec3f half    = col.extents * 0.5f;
    auto shape          = physics::upright_box(position + col.offset - half, position + col.offset + half);
    const auto* placed  = reg.try_get<spatial_component>(ent);
    const auto* moving  = reg.try_get<rigid_body_component>(ent);
    const auto* loose   = moving != nullptr ? reg.try_get<loose_body_component>(ent) : nullptr;
    // см. docs/physics-plan.md#4-вращение
    if (loose != nullptr || moving == nullptr) {
        if (const auto* turned = reg.try_get<transform_component>(ent)) {
            shape.axes   = physics::axes_of(turned->get_rotation());
            shape.center = position + shape.axes[0] * col.offset.x + shape.axes[1] * col.offset.y +
                shape.axes[2] * col.offset.z;
        }
    }
    const auto layer    = static_cast<physics::layer_mask>(
        col.passable || placed == nullptr ? spatial_layer::none : placed->get_layer()
    );
    if (bodies_of_.size() <= ent.index) {
        bodies_of_.resize(static_cast<std::size_t>(ent.index) + 1);
    }
    const bool walks          = moving != nullptr && loose == nullptr && !col.passable &&
        reg.try_get<character_controller_component>(ent) != nullptr;
    const auto motion         = loose != nullptr    ? physics::body_motion::loose
                              : walks             ? physics::body_motion::walker
                              : moving != nullptr ? physics::body_motion::driven
                                                  : physics::body_motion::fixed;
    const physics::body_matter matter{
        .mass   = loose != nullptr ? loose->mass_ : moving != nullptr ? moving->mass_ : 1.0f,
        .shoves = moving == nullptr || moving->shoving_,
    };
    const auto collides_with  = static_cast<physics::layer_mask>(col.collides_with);

    physics::body_id& body = bodies_of_[ent.index];
    if (!space_.contains(body) ||
        owner_entity(space_.owner_of(body)) != ent) {
        body = space_.add({
            .box           = shape,
            .layer         = layer,
            .owner         = (static_cast<uint64>(ent.generation) << 32U) | ent.index,
            .motion        = motion,
            .matter        = matter,
            .collides_with = collides_with,
        });
        if (moving != nullptr) {
            space_.set_velocity(body, moving->velocity_);
        }
        return;
    }
    space_.place(body, shape);
    space_.set_layer(body, layer);
    space_.set_motion(body, motion, matter, collides_with);
    if (physics::moves_itself(motion)) {
        space_.set_velocity(body, moving->velocity_);
    }
}

// см. docs/physics-plan.md#6-ведомые-тела
auto physics_system::drive_box(
    entity owner, std::size_t slot, const physics::oriented_box& box, spatial_layer_mask layer
) -> void {
    if (slot >= most_driven_boxes) {
        return;
    }
    if (driven_of_.size() <= owner.index) {
        driven_of_.resize(static_cast<std::size_t>(owner.index) + 1);
    }
    driven_box& held = driven_of_[owner.index][slot];
    if (!space_.contains(held.body) || held.owner != owner) {
        if (space_.contains(held.body)) {
            space_.remove(held.body);
        }
        held.owner = owner;
        held.body  = space_.add({
            .box    = box,
            .layer  = static_cast<physics::layer_mask>(layer),
            .owner  = (static_cast<uint64>(owner.generation) << 32U) | owner.index,
            .motion = physics::body_motion::driven,
        });
    } else if (frame_seconds_ > 0.0f) {
        space_.place(held.body, box);
        space_.set_velocity(held.body, (box.center - held.last.center) / frame_seconds_);
        space_.set_spin(held.body, physics::spin_between(held.last.axes, box.axes, frame_seconds_));
    }
    held.last = box;
    held.seen = true;
}

auto physics_system::release_undriven_() -> void {
    for (auto& boxes : driven_of_) {
        for (driven_box& held : boxes) {
            if (!held.seen && space_.contains(held.body)) {
                space_.remove(held.body);
                held.body = {};
            }
            held.seen = false;
        }
    }
}

// см. docs/physics-plan.md#6-ведомые-тела
auto physics_system::push_around(
    const vec3f& centre, float32 radius, float32 speed
) -> void {
    const vec3f reach{radius, radius, radius};
    static_cast<void>(space_.overlap(
        nullptr, physics::upright_box(centre - reach, centre + reach), physics::every_layer, found_bodies_
    ));
    for (const physics::body_id near : found_bodies_) {
        if (space_.motion_of(near) != physics::body_motion::loose) {
            continue;
        }
        vec3f away           = space_.box_of(near).center - centre;
        const float32 far    = math::length(away);
        if (far >= radius) {
            continue;
        }
        away                 = far > 1.0e-3f ? away / far : vec3f{0.0f, 1.0f, 0.0f};
        away                 = math::normalize(away + vec3f{0.0f, 0.5f, 0.0f});
        const entity owner   = owner_entity(space_.owner_of(near));
        const auto* loose    = world_->registry().try_get<loose_body_component>(owner);
        const float32 weight = loose != nullptr ? std::max(loose->mass_, 1.0f) : 1.0f;
        const float32 gained = speed * (1.0f - far / radius) / std::sqrt(weight);
        space_.set_velocity(near, space_.velocity_of(near) + away * gained);
        space_.wake(near);
    }
}

// см. docs/world.md#мебель-в-чанке
auto physics_system::add_fixed_box(
    entity owner, const physics::oriented_box& box, physics::layer_mask layer
) -> physics::body_id {
    return space_.add({
        .box    = box,
        .layer  = layer,
        .owner  = (static_cast<uint64>(owner.generation) << 32U) | owner.index,
        .motion = physics::body_motion::fixed,
    });
}

auto physics_system::remove_fixed_box(
    physics::body_id body
) -> void {
    if (space_.contains(body)) {
        space_.remove(body);
    }
}

auto physics_system::make_loose(
    entity ent, float32 mass
) -> void {
    loose_body_component made;
    made.mass_ = std::max(mass, least_loose_mass);
    world_->modify(ent).with<loose_body_component>(std::move(made));
}

auto physics_system::set_spin(
    entity ent, const vec3f& spin
) -> void {
    if (auto* loose = world_->registry().try_get<loose_body_component>(ent)) {
        loose->spin_ = spin;
    }
}

// см. docs/physics-plan.md#большой-мир-зоны-симуляции
auto physics_system::outside_zones_(
    const vec3f& position
) const -> bool {
    if (viewers_.empty()) {
        return false;
    }
    const auto* grid  = world_->system<world_grid_system>().grid();
    const vec3i chunk = grid->world_to_chunk_coord({
        static_cast<int32>(std::floor(position.x)), 0, static_cast<int32>(std::floor(position.z))
    });
    for (std::size_t index = 0; index < viewers_.size(); ++index) {
        const vec3i& seen = viewers_[index];
        if (std::max(std::abs(chunk.x - seen.x), std::abs(chunk.z - seen.z)) <= viewer_reach_[index]) {
            return false;
        }
    }
    return true;
}

// см. docs/physics-plan.md#что-будит-правка
auto physics_system::wake_under_edits_() -> void {
    const auto* grid  = world_->system<world_grid_system>().grid();
    const auto seen   = std::exchange(occupancy_seen_, grid->occupancy_serial());
    if (!seen || *seen == *occupancy_seen_ || loose_bodies_.empty()) {
        return;
    }

    const auto changes = grid->occupancy_changes_since(*seen);
    if (!changes) {
        for (const physics::body_id held : loose_bodies_) {
            space_.wake(held);
        }
        return;
    }

    const auto chunk_less = [](const vec3i& a, const vec3i& b) {
        return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
    };
    edited_chunks_.clear();
    for (const occupancy_change& change : *changes) {
        edited_chunks_.push_back(change.chunk);
    }
    std::ranges::sort(edited_chunks_, chunk_less);

    const auto chunk_at = [grid](const vec3f& at) {
        return grid->world_to_chunk_coord({
            static_cast<int32>(std::floor(at.x)),
            static_cast<int32>(std::floor(at.y)),
            static_cast<int32>(std::floor(at.z)),
        });
    };
    const auto edited = [&](const vec3i& low, const vec3i& high) {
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

// см. docs/physics-plan.md#7-существа-в-решателе
auto physics_system::settle_walkers_() -> void {
    world_->registry().for_each<character_controller_component, rigid_body_component, transform_component, collider_component>(
        [&](entity ent, const character_controller_component&, rigid_body_component& rb, const transform_component& placed,
            const collider_component& collider) {
            const auto shape = shape_of_(collider);
            if (!shape || !is_walker_(ent)) {
                return;
            }
            const body_shape& col = *shape;
            const physics::body_id body = body_of(ent);
            const vec3f now             = space_.box_of(body).center - col.offset;
            rb.velocity_                = space_.velocity_of(body);
            if (now != placed.get_position()) {
                rb.stepped_to_ = now;
                world_->system<transform_system>().modify(ent).set_position(now);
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
            subtree_.insert(subtree_.end(), links->get_children().begin(), links->get_children().end());
        }
    }
    for (auto it = subtree_.rbegin(); it != subtree_.rend(); ++it) {
        if (world_->registry().alive(*it)) {
            world_->destroy(*it);
        }
    }
}

// см. docs/physics-plan.md#3-решатель-без-вращения
auto physics_system::settle_loose_() -> void {
    auto& reg        = world_->registry();
    const auto* grid = world_->system<world_grid_system>().grid();
    fallen_.clear();
    reg.for_each<loose_body_component, rigid_body_component, transform_component, collider_component>(
        [&](entity ent, loose_body_component& loose, rigid_body_component& rb, transform_component& placed,
            const collider_component& collider) {
            const physics::body_id body = body_of(ent);
            const auto shape            = shape_of_(collider);
            if (!shape || !space_.contains(body)) {
                return;
            }
            const body_shape& col = *shape;
            const physics::oriented_box& box = space_.box_of(body);
            const vec3f was         = placed.get_position();
            const vec3f now         = box.center - box.axes[0] * col.offset.x - box.axes[1] * col.offset.y -
                box.axes[2] * col.offset.z;
            rb.stepped_from_        = was;
            rb.stepped_to_          = now;
            rb.velocity_            = space_.velocity_of(body);
            rb.grounded_            = space_.is_supported(body);
            loose.written_velocity_ = rb.velocity_;
            loose.spin_             = space_.spin_of(body);
            loose.written_spin_     = loose.spin_;
            loose.asleep_           = space_.is_asleep(body);
            const quat turned       = physics::orientation_of(box.axes);
            if (now != was || !math::approx_equal(turned, placed.get_rotation())) {
                world_->system<transform_system>().modify(ent).set_position(now).set_rotation(turned);
            }

            const vec3i chunk = grid->world_to_chunk_coord({
                static_cast<int32>(std::floor(now.x)), 0, static_cast<int32>(std::floor(now.z))
            });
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

auto physics_system::sync_bodies_() -> void {
    viewers_.clear();
    viewer_reach_.clear();
    world_->registry().for_each<world_view_component>([&](entity, const world_view_component& view) {
        viewers_.push_back(view.get_chunk_coord());
        viewer_reach_.push_back(
            std::min(simulation_columns, std::max(static_cast<int32>(view.get_view_distance()) - 1, 0))
        );
    });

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
    loose_bodies_.clear();
    reg.for_each<loose_body_component, rigid_body_component, transform_component>(
        [&](entity ent, loose_body_component& loose, rigid_body_component& rb, const transform_component& placed) {
            const physics::body_id body = body_of(ent);
            if (!space_.contains(body)) {
                return;
            }
            if (space_.motion_of(body) == physics::body_motion::loose) {
                loose_bodies_.push_back(body);
            }
            const vec3f wanted = rb.velocity_ + rb.impulse_;
            rb.impulse_        = {0.0f, 0.0f, 0.0f};
            if (wanted != loose.written_velocity_) {
                space_.set_velocity(body, wanted);
                space_.wake(body);
                loose.written_velocity_ = wanted;
            }
            if (loose.spin_ != loose.written_spin_) {
                space_.set_spin(body, loose.spin_);
                space_.wake(body);
                loose.written_spin_ = loose.spin_;
            }
            const bool frozen = outside_zones_(placed.get_position());
            space_.set_frozen(body, frozen);
            rb.frozen_ = frozen;
        }
    );
    wake_under_edits_();
}

auto physics_system::gather_bodies_(
    const spatial::aabb& bounds, spatial_layer_mask layers
) -> void {
    entity_query_cache_.clear();
    static_cast<void>(space_.overlap(
        nullptr, physics::upright_box(bounds.min, bounds.max), static_cast<physics::layer_mask>(layers), found_bodies_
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
    for (auto [ent, rb, tc] :
         reg.view<rigid_body_component, transform_component>()) {
        if (reg.try_get<loose_body_component>(ent) != nullptr) {
            continue;
        }
        auto position = tc.get_position();

        rb.stepped_from_ = position;
        rb.stepped_to_   = position;

        rb.velocity_.y += gravity_ * rb.gravity_scale_ * dt;

        if (auto* mi_ptr = reg.try_get<movement_intent_component>(ent)) {
            auto& mi = *mi_ptr;
            auto axes = mi.wish_axes_;

            if (axes & axis_flag::x) { rb.velocity_.x = mi.wish_velocity_.x; }
            if (axes & axis_flag::y) {
                rb.velocity_.y = mi.wish_velocity_.y;
                mi.wish_axes_  = static_cast<axis_flags>(axes & ~axis_flag::y);
            }
            if (axes & axis_flag::z) { rb.velocity_.z = mi.wish_velocity_.z; }
        }

        rb.velocity_ = rb.velocity_ + rb.impulse_;

        auto decay = 1.0f - rb.drag_ * dt;
        if (decay < 0.0f) {
            decay = 0.0f;
        }
        rb.impulse_ = rb.impulse_ * decay;
        if (math::dot(rb.impulse_, rb.impulse_) < impulse_epsilon * impulse_epsilon) {
            rb.impulse_ = {0.0f, 0.0f, 0.0f};
        }

        auto new_position = position + rb.velocity_ * dt;

        if (const auto shape = body_shape_of_(ent)) {
            const body_shape& col = *shape;
            auto half = col.extents * 0.5f;

            if (!are_chunks_loaded(new_position + col.offset, col.extents)) {
                rb.frozen_ = true;
                rb.velocity_ = {0.0f, 0.0f, 0.0f};
                rb.impulse_ = {0.0f, 0.0f, 0.0f};
                continue;
            }

            rb.frozen_     = false;
            rb.ride_probe_ = {};

            const auto voxel_size =
                static_cast<float32>(world_->system<world_grid_system>().grid()->world_units_per_voxel());
            if (const auto* rider = reg.try_get<character_controller_component>(ent);
                rider != nullptr && rider->get_leg_voxels() > 0.0f) {
                new_position   = ride_footing_(ent, rb, col, *rider, position, dt);
                rb.stepped_to_ = new_position;
                world_->system<transform_system>().modify(ent).set_position(new_position);
                refit_body_(ent, new_position, col);
                continue;
            }
            const auto substeps = std::max(
                1, static_cast<int32>(std::ceil(math::length(rb.velocity_ * dt) / (voxel_size * max_substep_voxels)))
            );
            const float32 sub_dt = dt / static_cast<float32>(substeps);

            new_position = position;
            rb.grounded_ = false;
            for (int32 sub = 0; sub < substeps; ++sub) {
                new_position = new_position + (rb.velocity_ * sub_dt);

                collision_result result{};
                measure_into(detailed_active_, stats_.voxel_collision_ms, [&] {
                    result = resolve_box_voxel(new_position + col.offset, half, rb.velocity_);
                });

                new_position = result.resolved_position - col.offset;
                rb.grounded_ = rb.grounded_ || result.grounded;

                measure_into(detailed_active_, stats_.entity_collision_ms, [&] {
                    resolve_entity_collisions(ent, new_position, rb.velocity_, half, col.offset);
                });
            }
            if (!rb.grounded_ && rb.velocity_.y <= 0.0f) {
                rb.grounded_ = rests_on_body_(ent, new_position, half, col.offset);
            }
            // см. docs/world.md#трение-об-опору
            if (rb.grounded_ && rb.ground_friction_ > 0.0f) {
                const float32 speed =
                    std::sqrt((rb.velocity_.x * rb.velocity_.x) + (rb.velocity_.z * rb.velocity_.z));
                const float32 kept =
                    speed > 0.0f ? std::max(speed - (rb.ground_friction_ * dt), 0.0f) / speed : 0.0f;
                rb.velocity_.x *= kept;
                rb.velocity_.z *= kept;
            }

        }

        rb.stepped_to_ = new_position;
        world_->system<transform_system>().modify(ent).set_position(new_position);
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

// см. docs/ENGINE.md#езда-по-опоре
auto physics_system::ride_footing_(
    entity ent, rigid_body_component& rb, const body_shape& col,
    const character_controller_component& walker, const vec3f& from, float32 dt
) -> vec3f {
    auto& grid               = *world_->system<world_grid_system>().grid();
    const float32 voxel_size = static_cast<float32>(grid.world_units_per_voxel());
    const solid_in_grid solid{grid};

    const vec3f half         = col.extents * 0.5f;
    const float32 height     = col.extents.y;
    const float32 leg        = std::min(walker.get_leg_voxels() * voxel_size, height * longest_leg_share);
    const float32 feet_below = half.y - col.offset.y;
    const bool may_climb     = walker.get_step_hop_voxels() > 0.0f;
    const float32 rise       = walker.get_ride_rise_speed();
    const float32 sink       = walker.get_ride_sink_speed();

    const vec3f wish{rb.velocity_.x, 0.0f, rb.velocity_.z};
    const float32 wish_speed = math::length(wish);
    const float32 pace       = walker.get_move_speed() > 0.0f
        ? std::clamp(wish_speed / walker.get_move_speed(), 0.0f, 1.0f)
        : 0.0f;
    const float32 lead       = walker.get_ride_lead_voxels() * voxel_size * pace;
    const vec3f heading      = wish_speed > 1.0f ? wish * (1.0f / wish_speed) : vec3f{0.0f, 0.0f, 0.0f};

    const auto under = [&](float32 x, float32 z) {
        return footprint{
            .x = x + col.offset.x, .z = z + col.offset.z, .half_x = half.x, .half_z = half.z
        };
    };

    struct ground {
        float32 stand = 0.0f;
        float32 ride  = 0.0f;
        bool found    = false;
    };
    const auto ground_at = [&](float32 x, float32 z, float32 feet) -> ground {
        const auto here = footing_under(solid, voxel_size, under(x, z), feet, leg);
        if (!here.found) {
            return {};
        }

        float32 ride = here.stand;
        if (lead <= ride_look_past) {
            return {.stand = here.stand, .ride = ride, .found = true};
        }
        for (const float32 way : {1.0f, -1.0f}) {
            if (way > 0.0f && !may_climb) {
                continue;
            }
            const float32 along_x = heading.x * way;
            const float32 along_z = heading.z * way;

            std::array<float32, ride_crossings> crossings{};
            std::size_t count = 0;
            const auto collect = [&](float32 centre, float32 half_width, float32 along) {
                if (std::abs(along) < 1.0e-4f) {
                    return;
                }
                const float32 edge = centre + (along > 0.0f ? half_width : -half_width);
                float32 wall       = along > 0.0f
                    ? std::ceil((edge - ride_look_past) / voxel_size) * voxel_size
                    : std::floor((edge + ride_look_past) / voxel_size) * voxel_size;
                for (; count < crossings.size(); wall += along > 0.0f ? voxel_size : -voxel_size) {
                    const float32 reached = std::max((wall - edge) / along, 0.0f);
                    if (reached > lead) {
                        break;
                    }
                    crossings[count++] = reached;
                }
            };
            collect(x + col.offset.x, half.x, along_x);
            collect(z + col.offset.z, half.z, along_z);

            for (std::size_t at = 0; at < count; ++at) {
                const float32 gone = crossings[at] + ride_look_past;
                const auto spot    = under(x + (along_x * gone), z + (along_z * gone));
                const auto there   = footing_under(solid, voxel_size, spot, feet, leg);
                if (!there.found || there.stand > here.stand + leg + footing_reach_slack) {
                    continue;
                }
                const float32 lifted = there.stand - (leg * crossings[at] / lead);
                if (lifted > ride && (way < 0.0f || body_fits(solid, voxel_size, spot, there.stand + leg,
                                                             there.stand + height))) {
                    ride = lifted;
                }
            }
        }
        return {.stand = here.stand, .ride = ride, .found = true};
    };

    float32 x    = from.x;
    float32 z    = from.z;
    float32 feet = from.y - feet_below;
    bool riding  = rb.grounded_ && rb.velocity_.y <= 0.0f;

    const auto substeps = std::max(
        1, static_cast<int32>(std::ceil(math::length(rb.velocity_ * dt) / (voxel_size * max_substep_voxels)))
    );
    const float32 sub_dt = dt / static_cast<float32>(substeps);
    const auto towards   = [&](float32 now, float32 goal) {
        return now + std::clamp(goal - now, -sink * sub_dt, rise * sub_dt);
    };

    for (int32 sub = 0; sub < substeps; ++sub) {
        if (riding) {
            const float32 wanted_x = rb.velocity_.x * sub_dt;
            const float32 wanted_z = rb.velocity_.z * sub_dt;
            const std::array<std::pair<float32, float32>, 3> tries{
                std::pair{wanted_x, wanted_z}, std::pair{wanted_x, 0.0f}, std::pair{0.0f, wanted_z}
            };

            bool moved = false;
            for (const auto& [move_x, move_z] : tries) {
                if (moved || (move_x == 0.0f && move_z == 0.0f)) {
                    continue;
                }
                const auto there = ground_at(x + move_x, z + move_z, feet);
                const bool off   = !there.found || there.ride < feet - leg - ride_drop_slack;
                const float32 stood = off ? feet : towards(feet, there.ride);

                if (!off && there.stand > stood + ride_climb_slack) {
                    continue;
                }
                if (!off && !may_climb && there.stand > feet + ride_climb_slack) {
                    continue;
                }
                if (!body_fits(
                        solid, voxel_size, under(x + move_x, z + move_z), stood + leg, stood + height
                    )) {
                    continue;
                }

                x += move_x;
                z += move_z;
                feet = stood;
                if (move_x == 0.0f) {
                    rb.velocity_.x = 0.0f;
                }
                if (move_z == 0.0f) {
                    rb.velocity_.z = 0.0f;
                }
                riding = !off;
                moved  = true;
            }

            if (!moved) {
                rb.velocity_.x = 0.0f;
                rb.velocity_.z = 0.0f;

                const auto here = ground_at(x, z, feet);
                if (!here.found || here.ride < feet - leg - ride_drop_slack) {
                    riding = false;
                } else {
                    const float32 stood = towards(feet, here.ride);
                    if (stood <= feet ||
                        body_fits(solid, voxel_size, under(x, z), stood + leg, stood + height)) {
                        feet = stood;
                    }
                }
            }
            rb.velocity_.y = 0.0f;
        } else {
            const vec3f centre{
                x + col.offset.x + (rb.velocity_.x * sub_dt),
                feet + half.y + (rb.velocity_.y * sub_dt),
                z + col.offset.z + (rb.velocity_.z * sub_dt)
            };

            collision_result result{};
            measure_into(detailed_active_, stats_.voxel_collision_ms, [&] {
                result = resolve_box_voxel(centre, half, rb.velocity_);
            });
            x    = result.resolved_position.x - col.offset.x;
            z    = result.resolved_position.z - col.offset.z;
            feet = result.resolved_position.y - half.y;

            if (result.grounded) {
                riding         = true;
                rb.velocity_.y = 0.0f;
            }
        }

        vec3f pushed{x, feet + feet_below, z};
        measure_into(detailed_active_, stats_.entity_collision_ms, [&] {
            resolve_entity_collisions(ent, pushed, rb.velocity_, half, col.offset);
        });
        x = pushed.x;
        z = pushed.z;
        // см. docs/ENGINE.md#опора-на-чужом-теле
        if (!riding || pushed.y - feet_below > feet) {
            feet = pushed.y - feet_below;
        }
    }

    const bool looking = riding && lead > ride_look_past;
    const vec3f reach{heading.x * lead, 0.0f, heading.z * lead};
    const vec3f corner{x + col.offset.x - half.x, feet - leg, z + col.offset.z - half.z};
    rb.ride_probe_ = {
        .ahead_corner  = corner + reach,
        .behind_corner = corner - reach,
        .size          = {col.extents.x, 2.0f * leg, col.extents.z},
        .looks_ahead   = looking && may_climb,
        .looks_behind  = looking,
    };

    // см. docs/ENGINE.md#опора-на-чужом-теле
    const vec3f settled{x, feet + feet_below, z};
    rb.grounded_ = riding ||
        (rb.velocity_.y <= 0.0f && rests_on_body_(ent, settled, half, col.offset));
    return settled;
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
        own != nullptr ? own->get_collides_with() : spatial_layer::character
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
        const bool beneath       =
            std::abs(their_center.x - center.x) < their_half.x + half_extents.x &&
            std::abs(their_center.z - center.z) < their_half.z + half_extents.z;
        if (under_feet && beneath) {
            return true;
        }
    }
    return false;
}

// см. docs/ENGINE.md#положение-для-показа
auto physics_system::show_between_steps_(float32 frame_seconds) -> void {
    const float32 into_step = clock_.into_step();
    const float32 behind    = 1.0f - into_step;

    auto& reg        = world_->registry();
    auto& transforms = world_->system<transform_system>();
    const auto voxel = static_cast<float32>(
        world_->system<world_grid_system>().grid()->world_units_per_voxel()
    );

    for (auto [ent, rb, tc] : reg.view<rigid_body_component, transform_component>()) {
        const vec3f back = rb.stepped_from_ - rb.stepped_to_;

        const bool moved_by_hand = tc.get_position() != rb.stepped_to_;
        const bool too_far =
            math::dot(back, back) > (longest_shown_step * voxel) * (longest_shown_step * voxel);

        const bool held    = moved_by_hand || too_far || rb.frozen_;
        const vec3f offset = held ? vec3f{0.0f, 0.0f, 0.0f} : back * behind;
        if (tc.get_shown_offset() != offset) {
            transforms.modify(ent).set_shown_offset(offset);
        }

        // см. docs/ENGINE.md#модель-опускается-мягче-тела
        float32 lift = 0.0f;
        if (rb.model_sink_seconds_ > 0.0f &&
            reg.try_get<transform_component>(rb.model_node_) != nullptr) {
            const float32 shown = tc.get_position().y + offset.y;
            if (!rb.model_height_known_ || held) {
                rb.model_height_       = shown;
                rb.model_height_known_ = true;
            } else {
                const float32 seconds =
                    rb.grounded_ ? rb.model_sink_seconds_ : rb.model_air_sink_seconds_;
                const float32 closer =
                    seconds > 0.0f ? 1.0f - std::exp(-frame_seconds / seconds) : 1.0f;
                rb.model_height_ += (shown - rb.model_height_) * closer;
                rb.model_height_ =
                    std::clamp(rb.model_height_, shown, shown + rb.model_lift_limit_);
            }
            lift = rb.model_height_ - shown;
        } else {
            rb.model_height_known_ = false;
        }
        if (lift != rb.model_lift_) {
            if (auto* follower = reg.try_get<transform_component>(rb.model_node_)) {
                const vec3f at = follower->get_position();
                transforms.modify(rb.model_node_)
                    .set_position({at.x, at.y + (lift - rb.model_lift_), at.z});
            }
            rb.model_lift_ = lift;
        }
    }
}

auto physics_system::are_chunks_loaded(
    const vec3f& position, const vec3f& extents
) const -> bool {
    auto* grid = world_->system<world_grid_system>().grid();
    const auto vs = static_cast<float32>(grid->world_units_per_voxel());
    auto half = extents * 0.5f;

    auto min_world = vec3i{
        static_cast<int32>(std::floor((position.x - half.x) / vs) * vs),
        0,
        static_cast<int32>(std::floor((position.z - half.z) / vs) * vs)
    };
    auto max_world = vec3i{
        static_cast<int32>(std::floor((position.x + half.x) / vs) * vs),
        0,
        static_cast<int32>(std::floor((position.z + half.z) / vs) * vs)
    };

    auto min_chunk = grid->world_to_chunk_coord(min_world);
    auto max_chunk = grid->world_to_chunk_coord(max_world);

    for (int32 cx = min_chunk.x; cx <= max_chunk.x; ++cx) {
        for (int32 cz = min_chunk.z; cz <= max_chunk.z; ++cz) {
            if (!grid->has_column({cx, cz})) {
                return false;
            }
        }
    }

    return true;
}

auto physics_system::resolve_box_voxel(
    vec3f center, const vec3f& half_extents, vec3f& velocity
) const -> collision_result {
    auto* grid = world_->system<world_grid_system>().grid();
    auto vs = static_cast<float32>(grid->world_units_per_voxel());
    auto vs_i = grid->world_units_per_voxel();
    bool grounded = false;

    vec3i cached_coord{std::numeric_limits<int32>::min(), 0, 0};
    chunk* cached_chunk = nullptr;

    const auto holds = [&](int32 vx, int32 vy, int32 vz) -> bool {
        const vec3i world_pos{vx * vs_i, vy * vs_i, vz * vs_i};

        const auto chunk_coord = grid->world_to_chunk_coord(world_pos);
        if (chunk_coord != cached_coord) {
            cached_coord = chunk_coord;
            cached_chunk = grid->get_chunk(chunk_coord);
        }
        return cached_chunk != nullptr &&
               !cached_chunk->get_voxel(grid->world_to_local_coord(world_pos) / vs_i).is_empty();
    };

    for (int32 iter = 0; iter < max_collision_iterations; ++iter) {
        auto entity_min = center - half_extents;
        auto entity_max = center + half_extents;

        auto min_vx = static_cast<int32>(std::floor(entity_min.x / vs));
        auto min_vy = static_cast<int32>(std::floor(entity_min.y / vs));
        auto min_vz = static_cast<int32>(std::floor(entity_min.z / vs));
        auto max_vx = static_cast<int32>(std::floor(entity_max.x / vs));
        auto max_vy = static_cast<int32>(std::floor(entity_max.y / vs));
        auto max_vz = static_cast<int32>(std::floor(entity_max.z / vs));

        float32 min_penetration = std::numeric_limits<float32>::max();
        vec3f push_direction{0.0f, 0.0f, 0.0f};
        bool found_collision = false;

        for (int32 vx = min_vx; vx <= max_vx; ++vx) {
            for (int32 vy = min_vy; vy <= max_vy; ++vy) {
                for (int32 vz = min_vz; vz <= max_vz; ++vz) {
                    if (!holds(vx, vy, vz)) {
                        continue;
                    }

                    auto voxel_min = vec3f{
                        static_cast<float32>(vx) * vs,
                        static_cast<float32>(vy) * vs,
                        static_cast<float32>(vz) * vs
                    };
                    auto voxel_max = vec3f{
                        voxel_min.x + vs,
                        voxel_min.y + vs,
                        voxel_min.z + vs
                    };

                    auto overlap_x = std::min(entity_max.x, voxel_max.x) - std::max(entity_min.x, voxel_min.x);
                    auto overlap_y = std::min(entity_max.y, voxel_max.y) - std::max(entity_min.y, voxel_min.y);
                    auto overlap_z = std::min(entity_max.z, voxel_max.z) - std::max(entity_min.z, voxel_min.z);

                    if (overlap_x <= 0.0f || overlap_y <= 0.0f || overlap_z <= 0.0f) {
                        continue;
                    }

                    auto voxel_center = (voxel_min + voxel_max) * 0.5f;
                    auto dir = center - voxel_center;

                    // см. docs/ENGINE.md#стык-вокселей-не-толкает-вбок
                    const int32 out_x = dir.x >= 0.0f ? 1 : -1;
                    const int32 out_y = dir.y >= 0.0f ? 1 : -1;
                    const int32 out_z = dir.z >= 0.0f ? 1 : -1;

                    const bool open_x = !holds(vx + out_x, vy, vz);
                    const bool open_y = !holds(vx, vy + out_y, vz);
                    const bool open_z = !holds(vx, vy, vz + out_z);
                    const bool buried = !open_x && !open_y && !open_z;

                    constexpr float32 no_way = std::numeric_limits<float32>::max();
                    const float32 cost_x = open_x || buried ? overlap_x : no_way;
                    const float32 cost_y = open_y || buried ? overlap_y : no_way;
                    const float32 cost_z = open_z || buried ? overlap_z : no_way;

                    vec3f push{0.0f, 0.0f, 0.0f};
                    float32 penetration = 0.0f;

                    if (cost_x <= cost_y && cost_x <= cost_z) {
                        penetration = overlap_x;
                        push.x      = static_cast<float32>(out_x);
                    } else if (cost_y <= cost_x && cost_y <= cost_z) {
                        penetration = overlap_y;
                        push.y      = static_cast<float32>(out_y);
                    } else {
                        penetration = overlap_z;
                        push.z      = static_cast<float32>(out_z);
                    }

                    if (penetration < min_penetration) {
                        min_penetration = penetration;
                        push_direction = push;
                        found_collision = true;
                    }
                }
            }
        }

        if (!found_collision) {
            break;
        }

        center = center + push_direction * min_penetration;

        auto vel_along_normal = math::dot(velocity, push_direction);
        if (vel_along_normal < 0.0f) {
            velocity = velocity - push_direction * vel_along_normal;
        }

        if (push_direction.y > 0.7f && velocity.y <= 0.0f) {
            grounded = true;
        }
    }

    return {center, grounded};
}

auto physics_system::resolve_entity_collisions(
    entity ent, vec3f& position, vec3f& velocity,
    const vec3f& half_extents, const vec3f& offset
) -> void {
    auto& reg       = world_->registry();
    const auto* own = reg.try_get<collider_component>(ent);
    if (own != nullptr && own->is_passable()) {
        return;
    }
    const spatial_layer_mask met = own != nullptr ? own->get_collides_with() : spatial_layer::character;

    auto center = position + offset;
    spatial::aabb entity_aabb{center - half_extents, center + half_extents};

    measure_into(detailed_active_, stats_.entity_query_ms, [&] {
        gather_bodies_(entity_aabb, met);
    });
    stats_.entity_query_results += static_cast<int32>(entity_query_cache_.size());

    // см. docs/physics-plan.md#7-существа-в-решателе
    const bool walks = is_walker_(ent);
    measure_into(detailed_active_, stats_.entity_resolve_ms, [&] {
        for (std::size_t index = 0; index < entity_query_cache_.size(); ++index) {
            const entity other = entity_query_cache_[index];
            if (other == ent || (walks && is_walker_(other))) {
                continue;
            }

            const auto met = met_box_of_(found_bodies_[index]);
            if (!met) {
                continue;
            }

            auto other_half   = met->half;
            auto other_center = met->center;

            auto overlap_x = std::min(center.x + half_extents.x, other_center.x + other_half.x)
                           - std::max(center.x - half_extents.x, other_center.x - other_half.x);
            auto overlap_y = std::min(center.y + half_extents.y, other_center.y + other_half.y)
                           - std::max(center.y - half_extents.y, other_center.y - other_half.y);
            auto overlap_z = std::min(center.z + half_extents.z, other_center.z + other_half.z)
                           - std::max(center.z - half_extents.z, other_center.z - other_half.z);

            if (overlap_x <= 0.0f || overlap_y <= 0.0f || overlap_z <= 0.0f) {
                continue;
            }

            auto dir = center - other_center;

            vec3f push{0.0f, 0.0f, 0.0f};
            float32 penetration = 0.0f;

            if (overlap_x <= overlap_y && overlap_x <= overlap_z) {
                penetration = overlap_x;
                push.x = dir.x >= 0.0f ? 1.0f : -1.0f;
            } else if (overlap_y <= overlap_x && overlap_y <= overlap_z) {
                penetration = overlap_y;
                push.y = dir.y >= 0.0f ? 1.0f : -1.0f;
            } else {
                penetration = overlap_z;
                push.z = dir.z >= 0.0f ? 1.0f : -1.0f;
            }

            center = center + push * penetration;
            entity_aabb = {center - half_extents, center + half_extents};

            auto vel_along = math::dot(velocity, push);
            if (vel_along < 0.0f) {
                velocity = velocity - push * vel_along;
            }
        }

    });
    position = center - offset;
}

physics_system::rigid_body_modifier::rigid_body_modifier(
    physics_system* system, entity ent
)
    : system_(system), entity_(ent) {}

auto physics_system::modify(
    entity ent
) -> rigid_body_modifier {
    return rigid_body_modifier(this, ent);
}

auto physics_system::rigid_body_modifier::set_velocity(
    const vec3f& vel
) -> rigid_body_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<rigid_body_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<rigid_body_component>(entity_);
    comp.velocity_ = vel;
    return *this;
}

auto physics_system::rigid_body_modifier::soften_descent(
    entity model, float32 seconds, float32 seconds_in_the_air, float32 lift_limit
) -> rigid_body_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<rigid_body_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<rigid_body_component>(entity_);
    comp.model_node_             = model;
    comp.model_sink_seconds_     = std::max(seconds, 0.0f);
    comp.model_air_sink_seconds_ = std::max(seconds_in_the_air, 0.0f);
    comp.model_lift_limit_       = std::max(lift_limit, 0.0f);
    return *this;
}

auto physics_system::rigid_body_modifier::set_gravity_scale(
    float32 scale
) -> rigid_body_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<rigid_body_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<rigid_body_component>(entity_);
    comp.gravity_scale_ = scale;
    return *this;
}

auto physics_system::rigid_body_modifier::add_impulse(
    const vec3f& impulse
) -> rigid_body_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<rigid_body_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<rigid_body_component>(entity_);
    comp.velocity_ = comp.velocity_ + impulse;
    return *this;
}

auto physics_system::rigid_body_modifier::add_external_impulse(
    const vec3f& impulse
) -> rigid_body_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<rigid_body_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<rigid_body_component>(entity_);
    comp.impulse_ = comp.impulse_ + impulse;
    return *this;
}

auto physics_system::rigid_body_modifier::set_mass(
    float32 mass
) -> rigid_body_modifier& {
    if (auto* comp = system_->world_->registry().try_get<rigid_body_component>(entity_)) {
        comp->mass_ = std::max(mass, least_loose_mass);
    }
    return *this;
}

auto physics_system::rigid_body_modifier::set_shoving(
    bool shoving
) -> rigid_body_modifier& {
    if (auto* comp = system_->world_->registry().try_get<rigid_body_component>(entity_)) {
        comp->shoving_ = shoving;
    }
    return *this;
}

auto physics_system::rigid_body_modifier::set_drag(
    float32 drag
) -> rigid_body_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<rigid_body_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<rigid_body_component>(entity_);
    comp.drag_ = drag;
    return *this;
}

auto physics_system::rigid_body_modifier::set_ground_friction(
    float32 slowing_per_second
) -> rigid_body_modifier& {
    if (auto* comp = system_->world_->registry().try_get<rigid_body_component>(entity_)) {
        comp->ground_friction_ = std::max(slowing_per_second, 0.0f);
    }
    return *this;
}

auto physics_system::shape_of_(
    const collider_component& collider
) -> std::optional<body_shape> {
    const collider_box* body = collider.get_body();
    if (body == nullptr) {
        return std::nullopt;
    }
    return body_shape{
        .extents       = body->size,
        .offset        = body->position,
        .passable      = collider.is_passable(),
        .collides_with = collider.get_collides_with(),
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
        return met_box{.center = (bounds.min + bounds.max) * 0.5f, .half = (bounds.max - bounds.min) * 0.5f};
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
