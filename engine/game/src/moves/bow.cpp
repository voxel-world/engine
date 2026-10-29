module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

constexpr std::string_view arrow_socket   = "hand_right";
constexpr float32 aim_origin_height       = 30.0f;
constexpr float32 longest_release_seconds = 2.0f;

auto draw_share(const bow_tuning& tuning, float32 power) -> float32 {
    const float32 weakest = tuning.bow_full_draw_seconds > 0.0f
        ? math::clamp(tuning.bow_quick_draw_seconds / tuning.bow_full_draw_seconds, 0.0f, 1.0f)
        : 1.0f;
    return weakest < 1.0f ? math::clamp((power - weakest) / (1.0f - weakest), 0.0f, 1.0f) : 1.0f;
}

auto arrow_speed(const bow_tuning& tuning, float32 power) -> float32 {
    return tuning.bow_quick_arrow_speed +
        (tuning.bow_full_arrow_speed - tuning.bow_quick_arrow_speed) * draw_share(tuning, power);
}

auto arrow_weight(const bow_tuning& tuning, float32 power) -> strike_weight {
    const float32 share = draw_share(tuning, power);
    return {
        .multiplier = tuning.bow_quick_multiplier +
            (tuning.bow_full_multiplier - tuning.bow_quick_multiplier) * share,
        .power = share >= 1.0f ? strike_power::heavy : strike_power::light,
    };
}

}  // namespace

bow_moves_system::bow_moves_system(
    ecs::world& w, asset::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto bow_moves_system::grant(
    ecs::entity fighter, const bow_table& moves
) -> void {
    if (!world_->has<bow_moves_component>(fighter)) {
        world_->modify(fighter).with<bow_moves_component>();
    }
    world_->get<bow_moves_component>(fighter).moves_ = moves;
    if (!world_->has<combat_tell_component>(fighter)) {
        world_->modify(fighter).with<combat_tell_component>();
    }
}

auto bow_moves_system::revoke(
    ecs::entity fighter
) -> void {
    if (auto* tell = world_->try_get<combat_tell_component>(fighter)) {
        *tell = {};
    }
    if (!world_->has<bow_moves_component>(fighter)) {
        return;
    }
    unnock_(fighter);
    world_->modify(fighter).without<bow_moves_component>();
    world_->system<ecs::animation_fsm_system>().modify(fighter).set_parameter("bow_state", 0.0f);
}

auto bow_moves_system::as_move_set() -> move_set {
    return {
        .item   = item_kind::bow,
        .arms   = loadout::bow,
        .grant  = [this](ecs::entity fighter, const move_table& moves) { grant(fighter, moves.bow); },
        .revoke = [this](ecs::entity fighter) { revoke(fighter); },
        .offer  = [this](ecs::entity fighter, ability_states& offered) {
            const auto* state = world_->try_get<bow_moves_component>(fighter);
            if (state == nullptr || !state->moves_.abilities) {
                return;
            }
            const auto arrows  = arrows_left(fighter);
            const bool stocked = !arrows || *arrows > 0;
            offer(offered, ability_id::volley, tuning_.volley_cost).stocked = stocked;
            offer(offered, ability_id::pin, tuning_.pin_cost).stocked       = stocked;
            offer(offered, ability_id::backstep, tuning_.backstep_cost);
        },
    };
}

auto bow_moves_system::rest_(
    bow_moves_component& state
) -> void {
    state.phase_           = bow_phase::rest;
    state.draw_seconds_    = 0.0f;
    state.draw_share_      = 0.0f;
    state.release_seconds_ = 0.0f;
    state.draw_ready_      = false;
    state.release_fired_   = false;
    state.arrow_loosed_    = false;
    state.cancel_open_     = false;
}

auto bow_moves_system::drop_draw_(
    ecs::entity ent, bow_moves_component& state
) -> void {
    if (state.phase_ == bow_phase::rest) {
        return;
    }
    const bool spent = state.arrow_loosed_;
    state.draw_owed_ = state.phase_ == bow_phase::drawing || state.phase_ == bow_phase::holding;
    rest_(state);
    if (!spent) {
        chores_.push_back({ent, bow_chore::unnock});
    }
}

auto bow_moves_system::nock_(
    ecs::entity fighter
) const -> void {
    const auto* state = world_->try_get<bow_moves_component>(fighter);
    const auto* body  = world_->try_get<humanoid_rig_component>(fighter);
    if (state == nullptr || body == nullptr || state->nocked_arrow_.is_valid() ||
        !body->get_hand_right().is_valid() || state->phase_ == bow_phase::rest) {
        return;
    }

    const auto arrow = world_->system<equipment_system>().attach(
        body->get_hand_right(), arrow_socket, arrow_prefab
    );
    world_->get<bow_moves_component>(fighter).nocked_arrow_ = arrow;
}

auto bow_moves_system::unnock_(
    ecs::entity fighter
) const -> void {
    auto* state      = world_->try_get<bow_moves_component>(fighter);
    const auto* body = world_->try_get<humanoid_rig_component>(fighter);
    if (state == nullptr || body == nullptr || !state->nocked_arrow_.is_valid()) {
        return;
    }

    const auto arrow     = state->nocked_arrow_;
    state->nocked_arrow_ = ecs::invalid_entity;
    world_->system<equipment_system>().detach(body->get_hand_right(), arrow_socket, arrow);
}

// см. docs/ENGINE.md#луч-прицела
auto bow_moves_system::sighted_heading_(
    const control_component& input, const vec3f& feet, const vec3f& from, ecs::entity fighter
) const -> vec3f {
    const vec3f look   = input.get_frame().look_direction();
    const vec3f origin =
        input.get_frame().aim_origin.value_or(feet + vec3f{0.0f, aim_origin_height, 0.0f});
    const float32 past = std::max(math::dot(from - origin, look), 0.0f);

    const vec3f far    = origin + look * (past + tuning_.bow_aim_reach);
    const auto sighted =
        world_->system<projectile_system>().first_hit(origin + look * past, far, fighter);
    const vec3f target = sighted ? sighted->point : far;

    const vec3f towards = target - from;
    return math::length(towards) > 1.0f ? math::normalize(towards) : look;
}

auto bow_moves_system::arrow_boxes_() -> const std::vector<ecs::collider_box>& {
    if (!arrow_boxes_cache_) {
        arrow_boxes_cache_.emplace();
        const auto scratch = world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
        ecs::apply_node(
            *world_, scratch, assets_->get_entity(arrow_prefab, item_model_node), assets_->library()
        );
        if (const auto* authored = world_->try_get<ecs::collider_component>(scratch)) {
            *arrow_boxes_cache_ = authored->get_boxes();
        }
        world_->destroy(scratch);
    }
    return *arrow_boxes_cache_;
}

// см. docs/ENGINE.md#новые-способности
auto bow_moves_system::shoot_(
    ecs::entity fighter, float32 yaw_degrees, const strike_weight& weight
) -> void {
    const auto* body  = world_->try_get<humanoid_rig_component>(fighter);
    const auto* input = world_->try_get<control_component>(fighter);
    if (body == nullptr || input == nullptr) {
        return;
    }

    const vec3f feet = world_->get<ecs::transform_component>(fighter).get_position();
    const vec3f zero{0.0f, 0.0f, 0.0f};
    const vec3f from = body->get_hand_right().is_valid()
        ? world_->get<ecs::transform_component>(body->get_hand_right()).get_world_matrix() * zero
        : feet + vec3f{0.0f, aim_origin_height, 0.0f};

    const vec3f ahead   = sighted_heading_(*input, feet, from, fighter);
    const float32 turn  = math::radians(yaw_degrees);
    const float32 sine  = std::sin(turn);
    const float32 cosine = std::cos(turn);
    const vec3f heading{
        (ahead.x * cosine) + (ahead.z * sine), ahead.y, (ahead.z * cosine) - (ahead.x * sine)
    };

    world_->system<projectile_system>().launch({
        .model          = assets_->get_model(arrow_prefab, item_model_node),
        .position       = from,
        .velocity       = heading * tuning_.bow_full_arrow_speed,
        .owner          = fighter,
        .weight         = weight,
        .boxes          = arrow_boxes_(),
        .leaves         = arrow_left_behind_(),
        .keep_in_ground = tuning_.arrow_keep_ground,
        .keep_in_body   = tuning_.arrow_keep_body,
    });
}

// см. docs/ENGINE.md#расход-стрел
auto bow_moves_system::arrows_left(
    ecs::entity fighter
) const -> std::optional<uint32> {
    const auto* outfit = world_->try_system<outfit_system>();
    if (outfit == nullptr || !world_->has<inventory_component>(fighter)) {
        return std::nullopt;
    }
    const auto kind = outfit->catalog().arrow_kind();
    if (!kind) {
        return std::nullopt;
    }
    return outfit->count_of(fighter, *kind);
}

auto bow_moves_system::has_arrows_(
    ecs::entity fighter, uint32 wanted
) const -> bool {
    const auto left = arrows_left(fighter);
    return !left || *left >= wanted;
}

auto bow_moves_system::take_arrows_(
    ecs::entity fighter, uint32 wanted
) const -> uint32 {
    const auto left = arrows_left(fighter);
    if (!left) {
        return wanted;
    }
    const uint32 taken = std::min(*left, wanted);
    if (taken > 0) {
        auto& outfit = world_->system<outfit_system>();
        static_cast<void>(outfit.spend(fighter, *outfit.catalog().arrow_kind(), taken));
    }
    return taken;
}

auto bow_moves_system::arrow_left_behind_() const -> std::optional<uint32> {
    const auto* outfit = world_->try_system<outfit_system>();
    return outfit != nullptr ? outfit->catalog().arrow_kind() : std::nullopt;
}

auto bow_moves_system::run_dry_(
    bow_moves_component& state
) const -> void {
    ++state.dry_count_;
    state.dry_seconds_ = tuning_.dry_flash_seconds;
}

auto bow_moves_system::cast_(
    ecs::entity ent, bow_moves_component& state, const input_frame& frame, bool free_hands,
    float32 delta_time
) -> void {
    auto& machines  = world_->system<ecs::animation_fsm_system>();
    auto& resources = world_->system<resource_system>();
    const auto& body = world_->get<body_status_component>(ent);

    const bool ready = free_hands && state.ability_ == bow_ability::none &&
        world_->get<locomotion_component>(ent).get_air_state() == air_state::ground;
    const bool idle  = ready && state.phase_ == bow_phase::rest;
    const auto begun = [&](float32& buffered, ability_id paid, float32 cost, float32 wait,
                           bow_ability ability, std::string_view trigger, bool allowed, uint32 arrows) {
        if (buffered < 0.0f || !allowed || state.ability_ != bow_ability::none) {
            return false;
        }
        buffered = -1.0f;
        if (!has_arrows_(ent, arrows)) {
            run_dry_(state);
            return false;
        }
        if (!resources.pay(ent, ability_def_of(paid).slot, cost, wait)) {
            ++state.refused_count_;
            return false;
        }
        state.ability_         = ability;
        state.ability_seconds_ = 0.0f;
        state.ability_fired_   = false;
        state.attack_buffered_ = -1.0f;
        machines.modify(ent).fire_trigger(std::string{trigger});
        return true;
    };

    static_cast<void>(begun(
        state.volley_buffered_, ability_id::volley, tuning_.volley_cost,
        tuning_.volley_cooldown_seconds, bow_ability::volley, "volley", idle, 1
    ));
    static_cast<void>(begun(
        state.pin_buffered_, ability_id::pin, tuning_.pin_cost, tuning_.pin_cooldown_seconds,
        bow_ability::pin, "pin", idle, 1
    ));
    if (begun(
            state.backstep_buffered_, ability_id::backstep, tuning_.backstep_cost,
            tuning_.backstep_cooldown_seconds, bow_ability::backstep, "bow_backstep", ready, 0
        )) {
        drop_draw_(ent, state);
        state.draw_owed_ = false;
        state.backstep_facing_ = heading_of(frame).forward;
        world_->system<effects_system>().start(
            ent, effect_kind::untouchable,
            tuning_.backstep_windup_seconds + tuning_.backstep_seconds, effect_source::ability
        );
    }

    age_input_buffer(state.volley_buffered_, delta_time);
    age_input_buffer(state.pin_buffered_, delta_time);
    age_input_buffer(state.backstep_buffered_, delta_time);

    if (state.ability_ == bow_ability::none) {
        return;
    }
    if (body.is_struck()) {
        state.ability_ = bow_ability::none;
        return;
    }

    auto& orders  = world_->get<body_orders_component>(ent);
    orders.stance = true;
    orders.busy   = true;

    const float32 windup = state.ability_ == bow_ability::pin ? tuning_.pin_windup_seconds
        : state.ability_ == bow_ability::backstep            ? tuning_.backstep_windup_seconds
                                                             : tuning_.ability_windup_seconds;
    state.ability_seconds_ += delta_time;
    if (!state.ability_fired_ && state.ability_seconds_ >= windup) {
        state.ability_fired_ = true;
        switch (state.ability_) {
            case bow_ability::volley:
                ++state.volley_count_;
                chores_.push_back({ent, bow_chore::volley});
                break;
            case bow_ability::pin:
                ++state.pin_count_;
                chores_.push_back({ent, bow_chore::pin});
                break;
            case bow_ability::backstep:
                ++state.backstep_count_;
                chores_.push_back({ent, bow_chore::backstep});
                machines.modify(ent).fire_trigger("backstep");
                break;
            case bow_ability::none:
                break;
        }
    }

    const float32 into_roll = state.ability_seconds_ - windup;
    if (state.ability_ == bow_ability::backstep && state.ability_fired_ &&
        into_roll < tuning_.backstep_seconds) {
        const float32 seconds = std::max(tuning_.backstep_seconds, math::epsilon);
        const float32 pace    = world_->get<ecs::character_controller_component>(ent).get_move_speed();
        const float32 share   = math::clamp(
            (into_roll - delta_time * 0.5f) / seconds, 0.0f, 1.0f
        );
        const float32 speed   = 1.5f * tuning_.backstep_distance / seconds * (1.0f - share * share);
        orders.committed      = true;
        orders.offer_drive({
            .move_input              = state.backstep_facing_ * (-speed / pace),
            .acceleration_seconds    = 0.0f,
            .deceleration_seconds    = 0.0f,
            .turn_degrees_per_second = world_->system<humanoid_system>().tuning().attack_turn_degrees_per_second,
            .facing                  = state.backstep_facing_,
            .rank                    = drive_rank::rush,
        });

        const float32 rolled = math::clamp(into_roll / seconds, 0.0f, 1.0f);
        const float32 half   = -std::numbers::pi_v<float32> * 1.5f * (rolled - rolled * rolled * rolled / 3.0f);
        const quat turn{std::sin(half), 0.0f, 0.0f, std::cos(half)};
        const vec3f pivot{0.0f, tuning_.backstep_pivot_height, 0.0f};
        const vec3f swung    = pivot - turned(turn, pivot);
        orders.tumble        = turn;
        orders.tumble_offset = swung;
        const auto steps     = static_cast<float32>(tuning_.backstep_floor.size() - 1);
        orders.lift          = -(swung.y + floor_at(tuning_.backstep_floor, rolled * steps)) +
            tuning_.backstep_hop_height * std::sin(std::numbers::pi_v<float32> * rolled);
    }

    const float32 whole = state.ability_ == bow_ability::backstep
        ? windup + tuning_.backstep_seconds + tuning_.backstep_recovery_seconds
        : std::max(tuning_.ability_seconds, windup);
    if (state.ability_seconds_ >= whole) {
        state.ability_ = bow_ability::none;
    }
}

// см. docs/ENGINE.md#луч-прицела
auto bow_moves_system::loose_(
    ecs::entity fighter
) const -> void {
    const auto* state = world_->try_get<bow_moves_component>(fighter);
    const auto* body  = world_->try_get<humanoid_rig_component>(fighter);
    const auto* input = world_->try_get<control_component>(fighter);
    if (state == nullptr || body == nullptr || input == nullptr) {
        return;
    }

    const vec3f feet = world_->get<ecs::transform_component>(fighter).get_position();
    const vec3f zero{0.0f, 0.0f, 0.0f};

    vec3f from = feet + vec3f{0.0f, aim_origin_height, 0.0f};
    if (state->nocked_arrow_.is_valid()) {
        from = world_->get<ecs::transform_component>(state->nocked_arrow_).get_world_matrix() * zero;
    } else if (body->get_hand_right().is_valid()) {
        from = world_->get<ecs::transform_component>(body->get_hand_right()).get_world_matrix() * zero;
    }

    auto& projectiles   = world_->system<projectile_system>();
    const vec3f heading = sighted_heading_(*input, feet, from, fighter);
    const float32 speed = arrow_speed(tuning_, state->shot_power_);

    std::vector<ecs::collider_box> boxes;
    if (const auto* authored = world_->try_get<ecs::collider_component>(state->nocked_arrow_)) {
        boxes = authored->get_boxes();
    }
    const auto weight = arrow_weight(tuning_, state->shot_power_);

    unnock_(fighter);
    if (take_arrows_(fighter, 1) == 0) {
        return;
    }
    projectiles.launch({
        .model          = assets_->get_model(arrow_prefab, item_model_node),
        .position       = from,
        .velocity       = heading * speed,
        .owner          = fighter,
        .weight         = weight,
        .boxes          = std::move(boxes),
        .leaves         = arrow_left_behind_(),
        .keep_in_ground = tuning_.arrow_keep_ground,
        .keep_in_body   = tuning_.arrow_keep_body,
    });
}

auto bow_moves_system::draw_(
    ecs::entity ent, bow_moves_component& state, const bearing& now, float32 delta_time
) -> void {
    if (!now.on_feet) {
        drop_draw_(ent, state);
    }
    state.draw_owed_ = state.draw_owed_ && now.held;

    const bool rested = state.phase_ == bow_phase::rest;
    const bool chains = state.phase_ == bow_phase::releasing && state.arrow_loosed_ &&
        state.cancel_open_;
    const bool asked  = state.attack_buffered_ >= 0.0f || (state.draw_owed_ && rested);
    if (asked && now.on_feet && (rested || chains) && !has_arrows_(ent, 1)) {
        state.draw_owed_       = false;
        state.attack_buffered_ = -1.0f;
        run_dry_(state);
    } else if (asked && now.on_feet && (rested || chains)) {
        state.draw_owed_ = false;
        rest_(state);
        state.attack_buffered_ = -1.0f;
        state.phase_           = bow_phase::drawing;
        chores_.push_back({ent, bow_chore::nock});
    }

    const float32 full = std::max(tuning_.bow_full_draw_seconds, math::epsilon);
    const bool focused = world_->system<effects_system>().is_active(ent, effect_kind::focus);
    const auto let_fly = [&] {
        state.shot_power_      = focused ? 1.0f : math::clamp(state.draw_seconds_ / full, 0.0f, 1.0f);
        state.phase_           = bow_phase::releasing;
        state.release_seconds_ = 0.0f;
        state.release_fired_   = false;
        state.arrow_loosed_    = false;
        state.cancel_open_     = false;
    };

    if (now.action_playing && state.phase_ != bow_phase::rest) {
        world_->system<ecs::animation_system>()
            .modify_player(ent)
            .layer(humanoid_action_layer)
            .set_playback_speed(
                state.phase_ == bow_phase::drawing ? tuning_.bow_draw_playback_rate : 1.0f
            );
    }

    const bool drawn = state.phase_ == bow_phase::drawing || state.phase_ == bow_phase::holding;
    if (drawn && !has_arrows_(ent, 1)) {
        drop_draw_(ent, state);
        state.draw_owed_ = false;
    }

    if (state.phase_ == bow_phase::drawing) {
        state.draw_seconds_ += delta_time * tuning_.bow_draw_playback_rate;
        if (!now.held && !state.moves_.quick_shots) {
            drop_draw_(ent, state);
            state.draw_owed_ = false;
        } else if (!now.held && state.draw_seconds_ >= tuning_.bow_quick_draw_seconds) {
            let_fly();
        } else if (state.draw_ready_ || state.draw_seconds_ >= full) {
            state.draw_seconds_ = full;
            state.phase_        = bow_phase::holding;
        }
    } else if (state.phase_ == bow_phase::holding) {
        if (!now.held) {
            let_fly();
        }
    } else if (state.phase_ == bow_phase::releasing) {
        state.release_seconds_ += delta_time;
        const bool clip_silent =
            state.release_seconds_ > tuning_.bow_release_fallback_seconds && !now.action_playing;
        const bool overdue = state.release_seconds_ > longest_release_seconds;
        if (!state.arrow_loosed_ && (state.release_fired_ || clip_silent || overdue)) {
            state.arrow_loosed_ = true;
            ++state.arrows_loosed_;
            chores_.push_back({ent, bow_chore::loose});
        } else if (state.arrow_loosed_ && (clip_silent || overdue)) {
            rest_(state);
        }
    }

    state.draw_share_ = state.phase_ == bow_phase::drawing || state.phase_ == bow_phase::holding
        ? math::clamp(state.draw_seconds_ / full, 0.0f, 1.0f)
        : 0.0f;
}

auto bow_moves_system::update(
    float32 delta_time
) -> void {
    auto& machines = world_->system<ecs::animation_fsm_system>();
    auto& bodies   = world_->system<humanoid_system>();

    chores_.clear();

    world_->for_each<bow_moves_component, body_status_component, control_component>(
        [&](ecs::entity ent, bow_moves_component& state, const body_status_component& body,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            state.dry_seconds_ = std::max(state.dry_seconds_ - delta_time, 0.0f);
            const auto& frame  = input.get_frame();
            const auto& layers = world_->get<ecs::animation_player_component>(ent);
            const float32 remembered = bodies.tuning().input_buffer_seconds;
            if (state.moves_.abilities) {
                if (frame.was_pressed(ability_def_of(ability_id::volley).action())) {
                    state.volley_buffered_ = remembered;
                }
                if (frame.was_pressed(ability_def_of(ability_id::pin).action())) {
                    state.pin_buffered_ = remembered;
                }
                if (frame.was_pressed(ability_def_of(ability_id::backstep).action())) {
                    state.backstep_buffered_ = remembered;
                }
            }
            if (body.is_frozen()) {
                if (frame.was_pressed(input_action::attack)) {
                    state.attack_buffered_ = remembered;
                    state.draw_owed_       = true;
                }
                return;
            }

            for (const auto& event : layers.get_fired_events()) {
                if (event.layer != humanoid_action_layer) {
                    continue;
                }
                if (event.name == "cancel.ok" && state.phase_ == bow_phase::releasing) {
                    state.cancel_open_ = true;
                } else if (event.name == "draw.ready" && state.phase_ == bow_phase::drawing) {
                    state.draw_ready_ = true;
                } else if (event.name == "arrow.release" && state.phase_ == bow_phase::releasing) {
                    state.release_fired_ = true;
                }
            }

            if (body.is_struck()) {
                drop_draw_(ent, state);
                state.draw_owed_       = false;
                state.attack_buffered_ = -1.0f;
            }
            if (frame.was_pressed(input_action::attack)) {
                state.attack_buffered_ = bodies.tuning().input_buffer_seconds;
                state.draw_owed_       = true;
            }

            const auto* dodge  = world_->try_get<dodge_component>(ent);
            const bool dodging = dodge != nullptr && dodge->is_mid_dodge();
            if (dodge != nullptr && dodge->has_just_started()) {
                state.attack_buffered_ = -1.0f;
                drop_draw_(ent, state);
            }

            const auto& moving = world_->get<locomotion_component>(ent);
            const bearing now{
                .on_feet        = !dodging && !body.is_body_locked() && !moving.has_leapt(),
                .held           = frame.is_held(input_action::attack),
                .action_playing = layers.has_layer(humanoid_action_layer) &&
                    layers.get_layer(humanoid_action_layer).is_active(),
            };
            cast_(ent, state, frame, now.on_feet, delta_time);
            if (state.ability_ == bow_ability::none) {
                draw_(ent, state, now, delta_time);
            } else {
                state.attack_buffered_ = -1.0f;
            }

            const bool standing = !dodging && !moving.has_leapt() && !body.is_dead();
            state.aiming_       = frame.is_held(input_action::block) && standing;

            const bool drawn = state.phase_ != bow_phase::rest;
            auto& orders     = world_->get<body_orders_component>(ent);
            orders.stance    = orders.stance || state.aiming_ || drawn;
            orders.unslowed  = orders.unslowed ||
                world_->system<effects_system>().is_active(ent, effect_kind::focus);
            orders.busy      = orders.busy || drawn;
            machines.modify(ent).set_parameter(
                "bow_state", static_cast<float32>(std::to_underlying(state.phase_))
            );

            age_input_buffer(state.attack_buffered_, delta_time);
        }
    );

    for (const auto& pending : chores_) {
        switch (pending.chore) {
            case bow_chore::nock:
                nock_(pending.fighter);
                break;
            case bow_chore::unnock:
                unnock_(pending.fighter);
                break;
            case bow_chore::loose:
                loose_(pending.fighter);
                break;
            case bow_chore::volley: {
                const uint32 full   = std::max(tuning_.volley_arrows, 1U);
                const uint32 arrows = take_arrows_(pending.fighter, full);
                const float32 step  = full > 1 ? tuning_.volley_cone_degrees / static_cast<float32>(full - 1) : 0.0f;
                const bool middle   = full % 2 == 1;
                // см. docs/ENGINE.md#расход-стрел
                for (uint32 index = 0; index < arrows; ++index) {
                    const uint32 ring    = middle ? (index + 1) / 2 : index / 2;
                    const float32 reach  = static_cast<float32>(ring) + (middle ? 0.0f : 0.5f);
                    const bool right     = (index % 2 == 1) == middle;
                    shoot_(
                        pending.fighter, step * reach * (right ? 1.0f : -1.0f),
                        {.multiplier = tuning_.volley_multiplier}
                    );
                }
                break;
            }
            case bow_chore::pin:
                if (take_arrows_(pending.fighter, 1) == 0) {
                    break;
                }
                shoot_(
                    pending.fighter, 0.0f,
                    {
                        .multiplier   = tuning_.pin_multiplier,
                        .power        = strike_power::heavy,
                        .stun_seconds = tuning_.pin_stun_seconds,
                    }
                );
                break;
            case bow_chore::backstep:
                if (take_arrows_(pending.fighter, 1) == 0) {
                    break;
                }
                shoot_(pending.fighter, 0.0f, {.multiplier = tuning_.backstep_multiplier});
                break;
        }
    }

    // см. docs/ENGINE.md#что-видно-со-стороны
    constexpr uint32 shot_ids = 0x40000000U;
    world_->for_each<bow_moves_component, combat_tell_component, control_component>(
        [&](ecs::entity, const bow_moves_component& state, combat_tell_component& tell,
            const control_component& input) {
            tell = {};
            const bow_phase phase = state.get_bow_phase();
            if (phase == bow_phase::drawing || phase == bow_phase::holding) {
                tell.kind     = threat_kind::shot;
                tell.aim      = input.get_frame().look_forward_flat();
                tell.id       = shot_ids + state.get_arrows_loosed() + 1;
                tell.imminent = phase == bow_phase::holding;
            }
        }
    );
}

}  // namespace vw::game
