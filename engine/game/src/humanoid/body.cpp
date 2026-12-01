module vw.game;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {
namespace {

constexpr std::string_view stance_step_prefix = "walk_";
constexpr std::string_view run_state          = "run";
constexpr float32 anchor_twist_radians        = 0.02f;
constexpr float32 anchor_lift_voxels          = 0.05f;
constexpr float32 longest_lock_seconds        = 2.0f;
constexpr float32 head_ignore_beyond_degrees  = 110.0f;

constexpr std::array<std::string_view, 3> hit_reactions{"hit", "hit_half", "hit_quarter"};

constexpr std::array<std::string_view, 6> part_names{
    "body",
    "head",
    "hand_right",
    "hand_left",
    "foot_right",
    "foot_left",
};

auto stun_effect_of(
    stagger_kind kind
) -> effect_kind {
    switch (kind) {
        case stagger_kind::guard_break:
            return effect_kind::guard_broken;
        case stagger_kind::parried:
            return effect_kind::parried;
        case stagger_kind::hit:
            break;
    }
    return effect_kind::stun;
}

auto wrapped_radians(
    float32 angle
) -> float32 {
    return std::atan2(std::sin(angle), std::cos(angle));
}

auto same_gait(
    const physics::walker_gait& one, const physics::walker_gait& other
) -> bool {
    return one.leg_voxels == other.leg_voxels && one.step_hop_voxels == other.step_hop_voxels &&
        one.rise_speed == other.rise_speed && one.sink_speed == other.sink_speed &&
        one.move_speed == other.move_speed && one.lead_voxels == other.lead_voxels;
}

auto lean_degrees(
    float32 acceleration, float32 full_acceleration, float32 full_degrees
) -> float32 {
    if (full_acceleration <= 0.0f) {
        return 0.0f;
    }
    return math::clamp(acceleration / full_acceleration, -1.0f, 1.0f) * full_degrees;
}

}  // namespace

auto turned(
    const quat& turn, const vec3f& v
) -> vec3f {
    const vec3f axis{turn.x, turn.y, turn.z};
    const vec3f t = math::cross(axis, v) * 2.0f;
    return v + t * turn.w + math::cross(axis, t);
}

auto approach_planar(
    const vec3f& now,
    const vec3f& goal,
    float32 speed,
    float32 speed_up_seconds,
    float32 slow_down_seconds,
    float32 delta_time
) -> vec3f {
    const bool slowing    = math::length_squared(goal) < math::length_squared(now);
    const float32 seconds = slowing ? slow_down_seconds : speed_up_seconds;
    const float32 step =
        seconds > 0.0f ? speed / seconds * delta_time : std::numeric_limits<float32>::max();
    const vec3f gap      = goal - now;
    const float32 length = math::length(gap);
    return length <= step ? goal : now + gap * (step / length);
}

auto turned_toward(
    const quat& now, const vec3f& facing, float32 degrees_per_second, float32 delta_time
) -> quat {
    if (math::length(facing) <= 0.001f) {
        return now;
    }
    const quat target       = math::quat_look_y(facing);
    const float32 alignment = math::clamp(std::abs(math::dot(now, target)), 0.0f, 1.0f);
    const float32 remaining = 2.0f * std::acos(alignment);
    const float32 step      = math::radians(degrees_per_second) * delta_time;
    if (remaining > step) {
        return math::slerp(now, target, step / remaining);
    }
    return remaining > 0.0f ? target : now;
}

auto dash_drive(
    const vec3f& direction,
    float32 distance,
    float32 seconds,
    float32 elapsed,
    float32 delta_time,
    const drive_tuning& drive,
    drive_rank rank
) -> body_drive {
    float32 speed = 0.0f;
    if (seconds > 0.0f) {
        const float32 share = math::clamp((elapsed + delta_time * 0.5f) / seconds, 0.0f, 1.0f);
        speed               = 1.5f * distance / seconds * (1.0f - share * share);
    }
    return {
        .move_input              = direction * (speed / drive.run_speed),
        .acceleration_seconds    = 0.0f,
        .deceleration_seconds    = 0.0f,
        .turn_degrees_per_second = drive.attack_turn_degrees_per_second,
        .facing                  = direction,
        .rank                    = rank,
    };
}

auto age_input_buffer(
    float32& seconds_left, float32 delta_time
) -> void {
    if (seconds_left < 0.0f) {
        return;
    }
    seconds_left -= delta_time;
    if (seconds_left < 0.0f) {
        seconds_left = -1.0f;
    }
}

auto stance_pace(
    const drive_tuning& tuning, const vec3f& move_dir, const vec3f& forward, const vec3f& right
) -> float32 {
    const float32 ahead = math::dot(move_dir, forward);
    const float32 aside = math::dot(move_dir, right);
    return ahead * ahead *
        (ahead >= 0.0f ? tuning.guard_speed_scale : tuning.guard_back_speed_scale) +
        aside * aside * tuning.guard_side_speed_scale;
}

auto heading_of(
    const command_frame& frame
) -> control_heading {
    control_heading heading;
    heading.forward    = frame.look_forward_flat();
    heading.right      = frame.look_right_flat();
    const vec3f pushed = heading.forward * frame.move_forward + heading.right * frame.move_right;
    heading.move_dir   = math::normalize(pushed);
    heading.pace       = std::min(math::length(pushed), 1.0f);
    heading.moving     = math::length(heading.move_dir) > math::epsilon;
    return heading;
}

humanoid_reaction_system::humanoid_reaction_system(
    ecs::world& w, ::vw::content::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto humanoid_reaction_system::update(
    float32 delta_time
) -> void {
    auto& animation = world_->system<ecs::animation_system>();

    world_->registry().for_each<body_status_component>(
        [&](ecs::entity ent, body_status_component& state) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            if (state.freeze_left > 0.0f) {
                const bool fresh   = state.freeze_fresh;
                state.freeze_fresh = false;
                state.freeze_left -= delta_time;
                if (state.freeze_left <= 0.0f) {
                    state.freeze_left                                             = 0.0f;
                    state.frozen                                                  = false;
                    world_->edit<ecs::animation_player_component>(ent).time_scale = 1.0f;
                } else if (fresh) {
                    state.frozen = false;
                } else {
                    state.frozen = true;
                    return;
                }
            }

            state.struck                = false;
            state.stagger_immunity_left = std::max(state.stagger_immunity_left - delta_time, 0.0f);
            if (state.stagger_tier > 0) {
                state.stagger_memory_left -= delta_time;
                if (state.stagger_memory_left <= 0.0f) {
                    state.stagger_tier = 0;
                }
            }

            for (const auto& event : world_->get<ecs::animation_events_component>(ent).fired) {
                if (event.layer != humanoid_locomotion_layer) {
                    continue;
                }
                if (event.name == "control.lock") {
                    state.body_locked         = true;
                    state.body_locked_seconds = 0.0f;
                } else if (event.name == "control.unlock") {
                    state.body_locked = false;
                }
            }

            if (state.blow == blow_kind::flinch) {
                state.blow = blow_kind::none;
                if (auto clip = assets_->load_clip(
                        ::vw::content::asset_ref{std::string{humanoid_flinch_clip}}
                    )) {
                    constexpr float32 fade_seconds = 0.06f;
                    auto& layer = world_->edit<ecs::animation_player_component>(ent).layer(
                        humanoid_reaction_layer
                    );
                    animation.blend_to(ent, humanoid_reaction_layer, std::move(clip));
                    layer.loop_mode = ::vw::content::animation_loop_mode::once;
                    layer.fade_out  = ::vw::content::transition{.duration = fade_seconds};
                    layer.play(::vw::content::transition{.duration = fade_seconds});
                }
            }
            if (state.blow != blow_kind::none) {
                state.struck              = true;
                state.body_locked         = true;
                state.body_locked_seconds = 0.0f;
                world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("dodge");
                if (state.blow == blow_kind::stagger) {
                    const std::size_t hit_tier =
                        std::clamp<std::size_t>(state.stagger_tier, 1, hit_reactions.size()) - 1;
                    std::string_view reaction = hit_reactions[hit_tier];
                    if (state.stagger == stagger_kind::guard_break) {
                        reaction = "guard_break";
                    } else if (state.stagger == stagger_kind::parried) {
                        reaction = "parried";
                    }
                    world_->edit<ecs::animation_fsm_component>(ent).fire_trigger(
                        std::string{reaction}
                    );
                }
                state.blow = blow_kind::none;
            }
            const auto* held      = world_->try_get<effects_component>(ent);
            const bool held_still = !state.dead && held != nullptr && held->is_held_still();
            if (state.dead) {
                state.body_locked = true;
            } else if (held_still) {
                state.body_locked         = true;
                state.body_locked_seconds = 0.0f;
            } else if (held != nullptr && held->has_let_go()) {
                state.body_locked = false;
            } else if (state.body_locked) {
                state.body_locked_seconds += delta_time;
                state.body_locked = state.body_locked_seconds <= longest_lock_seconds;
            }
            world_->edit<ecs::animation_fsm_component>(ent).set_parameter(
                "stunned", held_still ? 1.0f : 0.0f
            );
        }
    );
}

auto humanoid_reaction_system::stagger(
    ecs::entity fighter, float32 stun_seconds, stagger_kind kind
) -> bool {
    auto* state = world_->registry().try_get<body_status_component>(fighter);
    if (state == nullptr || state->dead) {
        return false;
    }
    if (kind == stagger_kind::hit) {
        if (state->stagger_immunity_left > 0.0f) {
            return false;
        }
        if (state->stagger_tier >= hit_reactions.size()) {
            state->stagger_tier          = 0;
            state->stagger_immunity_left = tuning_.stagger_immunity_seconds;
            return false;
        }
        ++state->stagger_tier;
        state->stagger_memory_left = tuning_.stagger_memory_seconds;
    }
    world_->system<effects_system>().start(
        fighter, stun_effect_of(kind), stun_seconds, effect_source::hit
    );
    state->stagger = kind;
    ++state->staggers;
    state->blow = blow_kind::stagger;
    return true;
}

auto humanoid_reaction_system::flinch(
    ecs::entity fighter
) -> bool {
    auto* state = world_->registry().try_get<body_status_component>(fighter);
    if (state == nullptr || state->dead || state->blow != blow_kind::none) {
        return false;
    }
    ++state->flinches;
    state->blow = blow_kind::flinch;
    return true;
}

auto humanoid_reaction_system::die(
    ecs::entity fighter
) -> bool {
    auto* state = world_->registry().try_get<body_status_component>(fighter);
    if (state == nullptr || state->dead) {
        return false;
    }
    state->dead = true;
    state->blow = blow_kind::death;
    if (world_->has<ecs::collider_component>(fighter)) {
        world_->edit<ecs::collider_component>(fighter).passable = true;
    }
    return true;
}

auto humanoid_reaction_system::revive(
    ecs::entity fighter
) -> bool {
    auto* state = world_->registry().try_get<body_status_component>(fighter);
    if (state == nullptr || !state->dead) {
        return false;
    }
    state->dead                  = false;
    state->blow                  = blow_kind::none;
    state->body_locked           = false;
    state->stagger_tier          = 0;
    state->stagger_immunity_left = 0.0f;
    if (world_->has<ecs::collider_component>(fighter)) {
        world_->edit<ecs::collider_component>(fighter).passable = false;
    }
    return true;
}

auto humanoid_reaction_system::freeze(
    ecs::entity fighter, float32 seconds
) -> void {
    auto* state = world_->registry().try_get<body_status_component>(fighter);
    if (state == nullptr || seconds <= 0.0f) {
        return;
    }
    state->freeze_left  = std::max(state->freeze_left, seconds);
    state->freeze_fresh = true;
    world_->edit<ecs::animation_player_component>(fighter).time_scale = 0.0f;
}

body_orders_system::body_orders_system(
    ecs::world& w
)
    : world_{&w} {}

auto body_orders_system::update(
    float32
) -> void {
    world_->for_each<ecs::edit<body_orders_component>>(
        [](ecs::entity, body_orders_component& orders) {
            orders = {.action_claim = orders.action_claim};
        }
    );
}

humanoid_system::humanoid_system(
    ecs::world& w, ::vw::content::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto humanoid_system::update(
    float32
) -> void {}

body_drive_system::body_drive_system(
    ecs::world& w
)
    : world_{&w} {}

body_air_system::body_air_system(
    ecs::world& w
)
    : world_{&w}, sent_{gait()} {}

body_pose_system::body_pose_system(
    ecs::world& w
)
    : world_{&w} {}

auto body_drive_system::burden(
    ecs::entity fighter, float32 pace_share
) -> void {
    if (auto* state = world_->try_edit<locomotion_component>(fighter)) {
        state->burden_pace = std::clamp(pace_share, 0.0f, 1.0f);
    }
}

auto humanoid_system::spawn(
    std::string_view body_prefab
) -> ecs::entity {
    const auto root =
        world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::rigid_body_component>()
            .with<ecs::collider_component>()
            .with<ecs::walker_gait_component>()
            .with<ecs::movement_intent_component>()
            .with<ecs::animation_player_component>()
            .with<ecs::animation_fsm_component>()
            .with<effects_component>()
            .get_entity();

    world_->edit<ecs::collider_component>(root).set_body(
        {12.0f, 28.0f, 12.0f}, {0.0f, 13.5f, 0.0f}
    );
    world_->edit<ecs::walker_gait_component>(root).gait = world_->system<body_air_system>().gait();

    world_->edit<ecs::spatial_component>(root).layer = ecs::spatial_layer::character;

    const auto pose =
        world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
    world_->system<ecs::hierarchy_system>().set_parent(pose, root);
    world_->edit<ecs::spatial_component>(pose).layer = ecs::spatial_layer::character;

    std::array<ecs::entity, 6> parts{};
    for (std::size_t index = 0; index < parts.size(); ++index) {
        parts[index] = create_body_part_(pose, body_prefab, part_names[index]);
    }

    attach_machines_(root, body_prefab);

    world_->modify(root)
        .with<humanoid_rig_component>(humanoid_rig_component{pose, parts})
        .with<body_status_component>()
        .with<locomotion_component>()
        .with<body_pose_component>()
        .with<body_orders_component>();
    return root;
}

auto humanoid_system::wear(
    ecs::entity fighter, std::string_view body_prefab
) -> bool {
    const auto* state = world_->try_get<humanoid_rig_component>(fighter);
    if (state == nullptr || assets_->get_prefab(body_prefab) == nullptr) {
        return false;
    }

    const auto& parts = state->get_parts();
    for (std::size_t index = 0; index < parts.size(); ++index) {
        if (auto model = assets_->get_model(body_prefab, part_names[index]);
            parts[index].is_valid() && model.valid()) {
            if (!world_->system<ecs::model_system>().assign_static(
                    parts[index], std::move(model)
                )) {
                return false;
            }
        }
    }
    return true;
}

auto humanoid_system::select_variant(
    ecs::entity fighter, std::size_t index
) -> std::expected<void, ecs::variant_error> {
    const auto* rig = world_->try_get<humanoid_rig_component>(fighter);
    if (rig == nullptr) {
        return std::unexpected(ecs::variant_error::no_slot);
    }
    const auto& parts = rig->get_parts();
    for (const ecs::entity part : parts) {
        const auto* slot = world_->try_get<ecs::variant_slot_component>(part);
        if (slot == nullptr) {
            return std::unexpected(ecs::variant_error::no_slot);
        }
        if (index >= slot->candidates.size()) {
            return std::unexpected(ecs::variant_error::out_of_range);
        }
        const auto& ref = slot->candidates[index];
        if (ref.extension() != ".voxm") {
            return std::unexpected(ecs::variant_error::unsupported_kind);
        }
        if (!assets_->library().load(ref)) {
            return std::unexpected(ecs::variant_error::load_failed);
        }
    }
    for (const ecs::entity part : parts) {
        if (auto applied =
                world_->system<ecs::variant_system>().apply(part, assets_->library(), index);
            !applied) {
            return std::unexpected(applied.error());
        }
    }
    return {};
}

auto humanoid_system::create_body_part_(
    ecs::entity parent, std::string_view body_prefab, std::string_view part_name
) const -> ecs::entity {
    const auto ent =
        world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();

    world_->system<ecs::hierarchy_system>().set_parent(ent, parent);

    const auto& node = assets_->get_entity(body_prefab, part_name);
    ecs::apply_node(*world_, ent, node, assets_->library());
    world_->edit<ecs::spatial_component>(ent).layer = ecs::spatial_layer::character;

    return ent;
}

auto humanoid_system::attach_machines_(
    ecs::entity root, std::string_view body_prefab
) const -> void {
    const auto* prefab = assets_->get_prefab(body_prefab);
    if (prefab == nullptr) {
        return;
    }

    for (std::size_t layer = 0; layer < prefab->fsm_refs.size(); ++layer) {
        const auto* data = assets_->get_fsm(prefab->fsm_refs[layer]);
        if (data == nullptr) {
            continue;
        }

        auto& machines = world_->edit<ecs::animation_fsm_component>(root);
        machines.add_machine(layer, assets_->make_fsm(*data));
        machines.declare_parameters(*data);
    }
}

auto body_pose_system::pace_steps_(
    ecs::entity ent
) const -> void {
    const auto& machines = world_->get<ecs::animation_fsm_component>(ent);
    if (machines.machine_count() <= humanoid_locomotion_layer) {
        return;
    }
    const auto* stepping = machines.machines[humanoid_locomotion_layer].get_current_state_node();
    if (stepping == nullptr) {
        return;
    }
    float32 authored = 0.0f;
    if (stepping->name.starts_with(stance_step_prefix)) {
        authored = tuning_.stance_step_speed;
    } else if (stepping->name == run_state) {
        authored = tuning_.run_step_speed;
    }
    if (authored <= 0.0f) {
        return;
    }

    const auto& wish     = world_->get<ecs::movement_intent_component>(ent).wish_velocity;
    const float32 planar = math::length(vec3f{wish.x, 0.0f, wish.z});
    world_->edit<ecs::animation_player_component>(ent)
        .layer(humanoid_locomotion_layer)
        .playback_speed = stepping->playback_speed * planar / authored;
}

auto body_pose_system::lean_(
    ecs::entity ent, const locomotion_component& moving, float32 delta_time
) const -> void {
    const ecs::entity posed = world_->get<humanoid_rig_component>(ent).get_pose();
    if (delta_time <= 0.0f || !posed.is_valid()) {
        return;
    }
    auto& state     = world_->edit<body_pose_component>(ent);
    const bool dead = world_->get<body_status_component>(ent).dead;

    const auto& wish = world_->get<ecs::movement_intent_component>(ent).wish_velocity;
    const vec3f planar_velocity{wish.x, 0.0f, wish.z};
    const vec3f acceleration = (planar_velocity - state.previous_planar_velocity) / delta_time;
    state.previous_planar_velocity = planar_velocity;

    const auto facing      = world_->get<ecs::transform_component>(ent).get_rotation();
    const float32 forward  = math::dot(acceleration, turned(facing, {0.0f, 0.0f, 1.0f}));
    const float32 sideways = math::dot(acceleration, turned(facing, {1.0f, 0.0f, 0.0f}));

    const auto& drive   = world_->system<body_drive_system>().tuning();
    const float32 speed = drive.run_speed;
    const float32 full_gain =
        drive.acceleration_seconds > 0.0f ? speed / drive.acceleration_seconds : 0.0f;
    const float32 full_loss =
        drive.deceleration_seconds > 0.0f ? speed / drive.deceleration_seconds : 0.0f;

    const float32 sprint_lean    = moving.sprinting ? tuning_.sprint_lean_degrees : 0.0f;
    const float32 target_forward = sprint_lean +
        (forward >= 0.0f ?
             lean_degrees(forward, full_gain, tuning_.lean_forward_degrees) :
             lean_degrees(forward, full_loss, tuning_.lean_back_degrees));
    const float32 target_right = lean_degrees(sideways, full_gain, tuning_.lean_side_degrees);

    const float32 follow = tuning_.lean_follow_seconds > 0.0f ?
        1.0f - std::exp(-delta_time / tuning_.lean_follow_seconds) :
        1.0f;
    auto& pose           = world_->edit<ecs::transform_component>(posed);

    const float32 model_lift = ease_model_(ent, state, dead, delta_time);
    const auto& orders       = world_->get<body_orders_component>(ent);

    if (orders.tumble) {
        state.lean_forward_degrees = 0.0f;
        state.lean_right_degrees   = 0.0f;
        pose.set_rotation(*orders.tumble);
        pose.set_position(orders.tumble_offset + vec3f{0.0f, orders.lift + model_lift, 0.0f});
        return;
    }

    state.lean_forward_degrees += (target_forward - state.lean_forward_degrees) * follow;
    state.lean_right_degrees += (target_right - state.lean_right_degrees) * follow;

    const float32 half_spin = orders.spin_radians * 0.5f;
    pose.set_rotation(
        quat{0.0f, std::sin(half_spin), 0.0f, std::cos(half_spin)} *
        math::euler_to_quat(
            {-math::radians(state.lean_forward_degrees),
             0.0f,
             math::radians(state.lean_right_degrees)}
        )
    );
    pose.set_position({0.0f, orders.lift + model_lift, 0.0f});
}

auto body_pose_system::ease_model_(
    ecs::entity ent, body_pose_component& state, bool dead, float32 delta_time
) const -> float32 {
    const auto* body = world_->try_get<ecs::rigid_body_state_component>(ent);
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (body == nullptr || grid == nullptr) {
        state.model_height_known = false;
        state.model_lift         = 0.0f;
        return 0.0f;
    }
    const vec3f at        = world_->get<ecs::transform_component>(ent).get_position();
    const float32 longest = ecs::transform_system::longest_shown_step *
        static_cast<float32>(grid->world_units_per_voxel());
    const vec3f moved    = at - state.model_followed;
    const bool held      = math::dot(moved, moved) > longest * longest || body->frozen;
    state.model_followed = at;

    if (dead || tuning_.model_sink_seconds <= 0.0f) {
        state.model_height_known = false;
        state.model_lift         = 0.0f;
        return 0.0f;
    }
    if (!state.model_height_known || held) {
        state.model_height       = at.y;
        state.model_height_known = true;
    } else {
        const float32 seconds =
            body->grounded ? tuning_.model_sink_seconds : tuning_.model_air_sink_seconds;
        const float32 closer = seconds > 0.0f ? 1.0f - std::exp(-delta_time / seconds) : 1.0f;
        state.model_height += (at.y - state.model_height) * closer;
        state.model_height = std::clamp(state.model_height, at.y, at.y + tuning_.model_lift_limit);
    }
    state.model_lift = state.model_height - at.y;
    return state.model_lift;
}

auto body_drive_system::keep_watch(
    ecs::entity fighter, bool watchful
) -> void {
    if (auto* state = world_->try_edit<locomotion_component>(fighter)) {
        state->watchful = watchful;
    }
}

auto body_pose_system::turn_head_(
    ecs::entity ent, const vec3f& look, float32 delta_time
) const -> void {
    const ecs::entity head = world_->get<humanoid_rig_component>(ent).get_head();
    if (!head.is_valid()) {
        return;
    }
    auto& state     = world_->edit<body_pose_component>(ent);
    const bool dead = world_->get<body_status_component>(ent).dead;

    const auto facing   = world_->get<ecs::transform_component>(ent).get_rotation();
    const vec3f forward = turned(facing, {0.0f, 0.0f, 1.0f});
    const vec3f body{forward.x, 0.0f, forward.z};

    float32 target = 0.0f;
    if (!dead && math::length(body) > math::epsilon && math::length(look) > math::epsilon) {
        const vec3f along   = math::normalize(body);
        const vec3f towards = math::normalize(vec3f{look.x, 0.0f, look.z});
        const float32 apart =
            math::degrees(std::atan2(math::cross(along, towards).y, math::dot(along, towards)));
        if (std::abs(apart) <= head_ignore_beyond_degrees) {
            target = math::clamp(apart, -tuning_.head_turn_degrees, tuning_.head_turn_degrees);
        }
    }

    const float32 follow = tuning_.head_follow_seconds > 0.0f ?
        1.0f - std::exp(-delta_time / tuning_.head_follow_seconds) :
        1.0f;
    state.head_yaw_degrees += (target - state.head_yaw_degrees) * follow;

    const float32 half = math::radians(state.head_yaw_degrees) * 0.5f;
    world_->system<ecs::animation_system>().adjustment(head).rotation =
        quat{0.0f, std::sin(half), 0.0f, std::cos(half)};
}

auto body_pose_system::plant_feet_(
    ecs::entity ent, const locomotion_component& moving, float32 delta_time
) const -> void {
    auto& state     = world_->edit<body_pose_component>(ent);
    const auto& rig = world_->get<humanoid_rig_component>(ent);
    const bool dead = world_->get<body_status_component>(ent).dead;
    const vec3f facing =
        turned(world_->get<ecs::transform_component>(ent).get_rotation(), {0.0f, 0.0f, 1.0f});
    const float32 body_yaw = std::atan2(facing.x, facing.z);
    const auto& wish       = world_->get<ecs::movement_intent_component>(ent).wish_velocity;
    const bool standing    = math::length(vec3f{wish.x, 0.0f, wish.z}) <= math::epsilon;
    const bool planting =
        (moving.braced || moving.watchful) && standing && !dead && moving.air == air_state::ground;
    const float32 step_seconds = std::max(tuning_.stance_turn_step_seconds, math::epsilon);

    if (!planting) {
        const float32 follow = 1.0f - std::exp(-delta_time / step_seconds);
        for (auto& foot : state.feet) {
            foot.twist -= foot.twist * follow;
            foot.lift -= foot.lift * follow;
            foot.step_elapsed = -1.0f;
            foot.plant_yaw    = body_yaw - foot.twist;
        }
    } else {
        for (auto& foot : state.feet) {
            if (foot.step_elapsed < 0.0f) {
                foot.twist = wrapped_radians(body_yaw - foot.plant_yaw);
                continue;
            }
            foot.step_elapsed += delta_time;
            const float32 u     = math::clamp(foot.step_elapsed / step_seconds, 0.0f, 1.0f);
            const float32 eased = u * u * (3.0f - 2.0f * u);
            foot.twist          = foot.step_from * (1.0f - eased);
            foot.lift = std::sin(std::numbers::pi_v<float32> * u) * tuning_.stance_turn_step_lift;
            if (u >= 1.0f) {
                foot.step_elapsed = -1.0f;
                foot.twist        = 0.0f;
                foot.lift         = 0.0f;
                foot.plant_yaw    = body_yaw;
                ++state.turn_steps;
            }
        }

        const bool stepping = std::ranges::any_of(state.feet, [](const auto& foot) {
            return foot.step_elapsed >= 0.0f;
        });
        if (!stepping) {
            const float32 step_at   = math::radians(tuning_.stance_turn_step_degrees);
            const float32 follow_at = math::radians(tuning_.stance_turn_follow_degrees);
            const auto wants_step   = [&](std::size_t index) {
                const float32 own   = std::abs(state.feet[index].twist);
                const float32 other = std::abs(state.feet[1 - index].twist);
                return own > step_at || (own > follow_at && other < follow_at);
            };
            const std::size_t turning_side =
                state.feet[0].twist + state.feet[1].twist > 0.0f ? 1 : 0;
            for (const std::size_t index : {turning_side, 1 - turning_side}) {
                if (wants_step(index)) {
                    state.feet[index].step_from    = state.feet[index].twist;
                    state.feet[index].step_elapsed = 0.0f;
                    break;
                }
            }
        }
    }

    const std::array<ecs::entity, 2> parts{rig.get_foot_left(), rig.get_foot_right()};
    for (std::size_t index = 0; index < parts.size(); ++index) {
        auto& foot = state.feet[index];
        if (!parts[index].is_valid()) {
            continue;
        }
        const bool unturned =
            std::abs(foot.twist) < anchor_twist_radians && foot.lift < anchor_lift_voxels;
        if (unturned) {
            foot.anchor = world_->get<ecs::transform_component>(parts[index]).get_position() -
                foot.turn_offset;
        }
        const float32 half = -foot.twist * 0.5f;
        const quat counter{0.0f, std::sin(half), 0.0f, std::cos(half)};
        foot.turn_offset =
            turned(counter, foot.anchor) - foot.anchor + vec3f{0.0f, foot.lift, 0.0f};
    }
}

auto body_pose_system::swing_legs_(
    ecs::entity ent, const locomotion_component& moving, float32 delta_time
) const -> void {
    auto& state     = world_->edit<body_pose_component>(ent);
    const auto& rig = world_->get<humanoid_rig_component>(ent);
    for (const auto& event : world_->get<ecs::animation_events_component>(ent).fired) {
        if (event.layer == humanoid_locomotion_layer && event.name == "footstep") {
            state.pushed_with_left = event.payload == "left";
        }
    }

    float32 target = 0.0f;
    if (moving.air != air_state::ground) {
        const auto& body      = world_->get<ecs::rigid_body_component>(ent);
        const float32 speed   = world_->system<body_drive_system>().tuning().run_speed;
        const vec3f velocity  = body.velocity;
        const float32 planar  = math::length(vec3f{velocity.x, 0.0f, velocity.z});
        const float32 reach   = speed > 0.0f ? math::clamp(planar / speed, 0.0f, 1.0f) : 0.0f;
        const float32 leading = state.pushed_with_left ? 1.0f : -1.0f;
        target                = leading * reach;
    }

    const float32 follow = tuning_.stride_follow_seconds > 0.0f ?
        1.0f - std::exp(-delta_time / tuning_.stride_follow_seconds) :
        1.0f;
    state.stride += (target - state.stride) * follow;

    const auto pitch = [this](float32 lead) {
        const float32 degrees = lead >= 0.0f ?
            -lead * tuning_.stride_lead_pitch_degrees :
            -lead * tuning_.stride_trail_pitch_degrees;
        const float32 half    = math::radians(degrees) * 0.5f;
        return quat{std::sin(half), 0.0f, 0.0f, std::cos(half)};
    };

    auto& animation         = world_->system<ecs::animation_system>();
    const float32 step      = state.stride * tuning_.stride_voxels;
    const float32 arm       = state.stride * tuning_.stride_arm_swing_voxels;
    const auto counter_turn = [](const body_pose_component::planted_foot& foot) {
        const float32 half = -foot.twist * 0.5f;
        return quat{0.0f, std::sin(half), 0.0f, std::cos(half)};
    };
    if (rig.get_foot_right().is_valid()) {
        const auto& planted  = state.feet[1];
        auto& adjusted       = animation.adjustment(rig.get_foot_right());
        adjusted.translation = vec3f{0.0f, 0.0f, step} + planted.turn_offset;
        adjusted.rotation    = counter_turn(planted) * pitch(state.stride);
    }
    if (rig.get_foot_left().is_valid()) {
        const auto& planted  = state.feet[0];
        auto& adjusted       = animation.adjustment(rig.get_foot_left());
        adjusted.translation = vec3f{0.0f, 0.0f, -step} + planted.turn_offset;
        adjusted.rotation    = counter_turn(planted) * pitch(-state.stride);
    }
    if (rig.get_hand_right().is_valid()) {
        animation.adjustment(rig.get_hand_right()).translation = {0.0f, 0.0f, -arm};
    }
    if (rig.get_hand_left().is_valid()) {
        animation.adjustment(rig.get_hand_left()).translation = {0.0f, 0.0f, arm};
    }
}

auto body_drive_system::face(
    ecs::entity fighter, const vec3f& direction
) -> void {
    if (auto* state = world_->try_edit<locomotion_component>(fighter)) {
        state->facing = direction;
    }
}

auto body_drive_system::update(
    float32 delta_time
) -> void {
    world_->for_each<ecs::edit<locomotion_component>, body_status_component, control_component>(
        [&](ecs::entity ent,
            locomotion_component& state,
            const body_status_component& status,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }
            if (status.frozen) {
                state.sprinting = false;
                state.drive     = {};
                return;
            }

            const auto& frame   = input.frame;
            const auto heading  = heading_of(frame);
            const auto& orders  = world_->get<body_orders_component>(ent);
            const auto* dodging = world_->try_get<dodge_component>(ent);
            const bool locked   = status.body_locked;
            const bool on_feet =
                !(dodging != nullptr && dodging->dodging) && !state.leapt && !status.dead;

            const auto& layers        = world_->get<ecs::animation_player_component>(ent);
            const bool action_playing = layers.has_layer(humanoid_action_layer) &&
                layers.layer(humanoid_action_layer).is_active();

            state.in_stance = orders.stance && on_feet;
            state.braced    = state.in_stance && !orders.striking && !locked;
            state.committed = orders.committed;
            state.attacking = action_playing || orders.busy;
            world_->edit<ecs::rigid_body_component>(ent).shoving = !orders.striking;
            world_->edit<ecs::animation_fsm_component>(ent).set_parameter(
                "stance", state.in_stance ? 1.0f : 0.0f
            );

            body_drive drive;
            const bool wants_sprint  = frame.is_held(command_action::sprint);
            const bool was_sprinting = state.sprinting;
            state.sprint_spent       = state.sprint_spent && wants_sprint;
            state.sprinting          = false;
            if (orders.drive) {
                drive = *orders.drive;
            } else if (state.braced) {
                const float32 pace = orders.unslowed ?
                    1.0f :
                    stance_pace(tuning_, heading.move_dir, heading.forward, heading.right);
                drive              = {
                                 .move_input              = heading.moving ?
                                                  heading.move_dir * (pace * state.burden_pace) :
                                                  vec3f{0.0f, 0.0f, 0.0f},
                                 .acceleration_seconds    = tuning_.acceleration_seconds,
                                 .deceleration_seconds    = tuning_.deceleration_seconds,
                                 .turn_degrees_per_second = tuning_.guard_turn_degrees_per_second,
                                 .facing                  = heading.forward,
                };
            } else {
                const bool steering = heading.moving && !locked;
                const bool free     = !state.attacking && !state.committed;
                const bool footed   = state.air == air_state::ground || was_sprinting;
                state.sprinting = steering && wants_sprint && !state.sprint_spent && free && footed;
                if (state.sprinting) {
                    auto& stamina      = world_->system<stamina_system>();
                    const float32 cost = stamina.tuning().sprint_per_second * delta_time;
                    state.sprinting    = stamina.drain(ent, cost);
                    state.sprint_spent = !state.sprinting;
                }
                const float32 sprint = state.sprinting ? tuning_.sprint_pace : 1.0f;
                drive                = {
                                   .move_input              = steering ?
                                                    heading.move_dir * (heading.pace * state.burden_pace * sprint) :
                                                    vec3f{0.0f, 0.0f, 0.0f},
                                   .acceleration_seconds    = state.sprinting ?
                                          tuning_.sprint_acceleration_seconds / tuning_.sprint_pace :
                                          tuning_.acceleration_seconds,
                                   .deceleration_seconds    = tuning_.deceleration_seconds,
                                   .turn_degrees_per_second = tuning_.run_turn_degrees_per_second,
                };
                if (steering) {
                    state.watch_turning = false;
                    drive.facing        = heading.move_dir;
                } else if (state.watchful && !locked) {
                    const auto& placed = world_->get<ecs::transform_component>(ent);
                    const vec3f body   = turned(placed.get_rotation(), {0.0f, 0.0f, 1.0f});
                    const float32 off  = std::abs(
                        math::degrees(wrapped_radians(
                            std::atan2(heading.forward.x, heading.forward.z) -
                            std::atan2(body.x, body.z)
                        ))
                    );
                    state.watch_turning = off > tuning_.watch_turn_degrees ||
                        (state.watch_turning && off > tuning_.watch_settle_degrees);
                    if (state.watch_turning) {
                        drive.facing                  = heading.forward;
                        drive.turn_degrees_per_second = tuning_.watch_turn_degrees_per_second;
                    } else {
                        drive.facing = body;
                    }
                }
            }

            if (world_->system<effects_system>().is_active(ent, effect_kind::rooted)) {
                drive.move_input = {0.0f, 0.0f, 0.0f};
            }
            if (drive.facing) {
                state.facing = *drive.facing;
            }
            state.drive = drive;
        }
    );
}

locomotion_system::locomotion_system(
    ecs::world& w
)
    : world_{&w} {}

auto locomotion_system::update(
    float32 delta_time
) -> void {
    const float32 run = world_->system<body_drive_system>().tuning().run_speed;
    const auto& rules = world_->system<body_air_system>().tuning();

    world_->for_each<
        ecs::edit<locomotion_component>,
        ecs::rigid_body_state_component,
        ecs::movement_intent_component>(
        [&](ecs::entity ent,
            locomotion_component& state,
            const ecs::rigid_body_state_component& contact,
            const ecs::movement_intent_component& intent) {
            const auto forget = [&] {
                state.jump_wanted      = false;
                state.drive.move_input = {0.0f, 0.0f, 0.0f};
            };
            if (contact.frozen) {
                forget();
                return;
            }
            const body_drive& drive = state.drive;
            const vec3f& wish       = intent.wish_velocity;
            ecs::wish_planar(
                world_->edit<ecs::movement_intent_component>(ent),
                approach_planar(
                    {wish.x, 0.0f, wish.z},
                    {drive.move_input.x * run, 0.0f, drive.move_input.z * run},
                    run,
                    drive.acceleration_seconds,
                    drive.deceleration_seconds,
                    delta_time
                )
            );

            const bool waiting = (intent.wish_axes & ecs::axis_flag::y) != 0;
            if (contact.grounded) {
                state.seconds_off_ground  = 0.0f;
                state.left_ground_by_jump = state.left_ground_by_jump && waiting;
            } else if (state.seconds_off_ground < std::numeric_limits<float32>::max()) {
                state.seconds_off_ground += delta_time;
            }
            const bool within_coyote =
                !state.left_ground_by_jump && state.seconds_off_ground <= rules.coyote_seconds;
            if (state.jump_wanted && !waiting && (contact.grounded || within_coyote)) {
                ecs::launch(world_->edit<ecs::movement_intent_component>(ent), rules.jump_impulse);
                state.left_ground_by_jump = true;
                state.jump_buffered       = -1.0f;
                ++state.jump_count;
            }

            const quat now = world_->get<ecs::transform_component>(ent).get_rotation();
            const quat facing =
                turned_toward(now, state.facing, drive.turn_degrees_per_second, delta_time);
            if (facing != now) {
                world_->edit<ecs::transform_component>(ent).set_rotation(facing);
            }
            forget();
        }
    );
}

auto body_air_system::gait() const -> physics::walker_gait {
    return {
        .leg_voxels      = tuning_.leg_voxels,
        .step_hop_voxels = tuning_.step_hop_voxels,
        .rise_speed      = std::max(tuning_.ride_rise_speed, 1.0f),
        .sink_speed      = std::max(tuning_.ride_sink_speed, 1.0f),
        .move_speed      = world_->system<body_drive_system>().tuning().run_speed,
        .lead_voxels     = std::max(tuning_.ride_lead_voxels, 0.0f),
    };
}

auto body_air_system::update(
    float32 delta_time
) -> void {
    const auto& keys = world_->system<body_drive_system>().tuning();
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    const auto block = static_cast<float32>(
        grid != nullptr ? grid->world_units_per_voxel() : ecs::default_world_units_per_voxel
    );

    if (const physics::walker_gait wanted = gait(); !same_gait(wanted, sent_)) {
        sent_ = wanted;
        world_->for_each<ecs::edit<ecs::walker_gait_component>, locomotion_component>(
            [&](ecs::entity, ecs::walker_gait_component& walker, const locomotion_component&) {
                walker.gait = wanted;
            }
        );
    }

    world_->for_each<ecs::edit<locomotion_component>, body_status_component, control_component>(
        [&](ecs::entity ent,
            locomotion_component& state,
            const body_status_component& status,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }
            const auto& contact = world_->get<ecs::rigid_body_state_component>(ent);
            const auto& frame   = input.frame;
            const auto& body    = world_->get<ecs::rigid_body_component>(ent);
            if (status.frozen) {
                if (frame.was_pressed(command_action::jump)) {
                    state.jump_buffered = keys.input_buffer_seconds;
                }
                return;
            }

            if (status.struck) {
                state.jump_buffered = -1.0f;
            }
            if (frame.was_pressed(command_action::jump)) {
                state.jump_buffered = keys.input_buffer_seconds;
            }
            const auto* dodging  = world_->try_get<dodge_component>(ent);
            const bool mid_dodge = dodging != nullptr && dodging->is_dodging();
            state.jump_wanted    = state.jump_buffered >= 0.0f && !status.body_locked && !mid_dodge;

            const air_state before = state.air;
            if (contact.grounded) {
                state.air = air_state::ground;
            } else if (state.left_ground_by_jump && body.velocity.y > 0.0f) {
                state.air = air_state::rising;
            } else if (state.left_ground_by_jump ||
                       state.seconds_off_ground > tuning_.fall_after_seconds) {
                state.air = air_state::falling;
            }
            state.leapt = state.air != air_state::ground && state.left_ground_by_jump;
            world_->edit<ecs::animation_fsm_component>(ent).set_parameter(
                "air_state", static_cast<float32>(std::to_underlying(state.air))
            );

            const float32 height = world_->get<ecs::transform_component>(ent).get_position().y;
            if (state.air != air_state::ground) {
                state.air_top       = std::max(state.air_top, height);
                state.air_from_jump = state.air_from_jump || state.left_ground_by_jump;
            } else if (before != air_state::ground) {
                const float32 from  = state.air_from_jump ? state.ground_height : state.air_top;
                const bool hard     = from - height > tuning_.hard_landing_voxels * block;
                state.air_from_jump = false;
                if (hard) {
                    ++state.hard_landings;
                    world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("land_hard");
                } else {
                    ++state.soft_landings;
                    world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("land");
                }
            }
            if (contact.grounded) {
                state.ground_height = height;
                state.air_top       = height;
            }

            age_input_buffer(state.jump_buffered, delta_time);
        }
    );
}

auto body_pose_system::update(
    float32 delta_time
) -> void {
    world_->for_each<locomotion_component, body_status_component, control_component>(
        [&](ecs::entity ent,
            const locomotion_component& state,
            const body_status_component& status,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent) || status.frozen) {
                return;
            }
            pace_steps_(ent);
            lean_(ent, state, delta_time);
            turn_head_(ent, heading_of(input.frame).forward, delta_time);
            plant_feet_(ent, state, delta_time);
            swing_legs_(ent, state, delta_time);
        }
    );
}

}  // namespace vw::game
