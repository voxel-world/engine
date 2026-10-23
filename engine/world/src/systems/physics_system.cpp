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

            const grid_voxels ground{*world_->system<world_grid_system>().grid()};
            if (const auto* rider = reg.try_get<character_controller_component>(ent);
                rider != nullptr && rider->get_leg_voxels() > 0.0f) {
                physics::walker_state state{
                    .position = position, .velocity = rb.velocity_, .riding = rb.grounded_
                };
                measure_into(detailed_active_, stats_.voxel_collision_ms, [&] {
                    rb.ride_probe_ = physics::walk(
                        ground, physics::walker_box{.extents = col.extents, .offset = col.offset},
                        physics::walker_gait{
                            .leg_voxels      = rider->get_leg_voxels(),
                            .step_hop_voxels = rider->get_step_hop_voxels(),
                            .rise_speed      = rider->get_ride_rise_speed(),
                            .sink_speed      = rider->get_ride_sink_speed(),
                            .move_speed      = rider->get_move_speed(),
                            .lead_voxels     = rider->get_ride_lead_voxels(),
                        },
                        state, dt
                    );
                });
                new_position = state.position;
                rb.velocity_ = state.velocity;
                // см. docs/ENGINE.md#опора-на-чужом-теле
                rb.grounded_ = state.riding ||
                    (rb.velocity_.y <= 0.0f && rests_on_body_(ent, new_position, half, col.offset));
                rb.stepped_to_ = new_position;
                world_->system<transform_system>().modify(ent).set_position(new_position);
                refit_body_(ent, new_position, col);
                continue;
            }
            const auto substeps = std::max(
                1, static_cast<int32>(std::ceil(
                       math::length(rb.velocity_ * dt) / (ground.cell_units() * physics::max_substep_voxels)
                   ))
            );
            const float32 sub_dt = dt / static_cast<float32>(substeps);

            new_position = position;
            rb.grounded_ = false;
            for (int32 sub = 0; sub < substeps; ++sub) {
                new_position = new_position + (rb.velocity_ * sub_dt);

                physics::box_slide slid{};
                measure_into(detailed_active_, stats_.voxel_collision_ms, [&] {
                    slid = physics::slide_box(ground, new_position + col.offset, half, rb.velocity_);
                });

                new_position = slid.centre - col.offset;
                rb.grounded_ = rb.grounded_ || slid.grounded;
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
