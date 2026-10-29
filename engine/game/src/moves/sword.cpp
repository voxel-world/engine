module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

constexpr float32 longest_swing_seconds = 2.0f;
constexpr uint32 chain_length           = 3;
constexpr uint32 telegraphed_chain_length = 2;
constexpr uint32 swings_per_strike      = 64;

auto wrapped_radians(float32 angle) -> float32 {
    return std::atan2(std::sin(angle), std::cos(angle));
}

auto lunge_travel_seconds(const sword_tuning& tuning) -> float32 {
    return tuning.attack_playback_rate > 0.0f ? tuning.lunge_seconds / tuning.attack_playback_rate
                                              : 0.0f;
}

auto lunge_reach(const sword_tuning& tuning, strike_kind strike, uint32 chain_step) -> float32 {
    switch (strike) {
        case strike_kind::overhead:
        case strike_kind::heavy:
        case strike_kind::telegraphed_heavy:
            return tuning.charged_lunge_distance;
        case strike_kind::pommel:
            return tuning.pommel_lunge_distance;
        case strike_kind::whirl:
            return 0.0f;
        case strike_kind::none:
        case strike_kind::light:
        case strike_kind::telegraphed:
            break;
    }
    return chain_step == chain_length ? tuning.finisher_lunge_distance : tuning.lunge_distance;
}

auto lunge_speed(const sword_tuning& tuning, float32 distance, float32 seconds_into_lunge)
    -> float32 {
    const float32 seconds = lunge_travel_seconds(tuning);
    if (seconds <= 0.0f) {
        return 0.0f;
    }
    const float32 progress = seconds_into_lunge / seconds;
    if (progress < 0.0f || progress >= 1.0f) {
        return 0.0f;
    }
    return 2.0f * distance / seconds * (1.0f - progress);
}

}  // namespace

sword_moves_system::sword_moves_system(
    ecs::world& w
)
    : world_{&w} {}

auto sword_moves_system::grant(
    ecs::entity fighter, const sword_table& moves
) -> void {
    if (!world_->has<sword_moves_component>(fighter)) {
        world_->modify(fighter).with<sword_moves_component>();
    }
    world_->get<sword_moves_component>(fighter).moves_ = moves;
    if (!world_->has<combat_tell_component>(fighter)) {
        world_->modify(fighter).with<combat_tell_component>();
    }
    if (const auto* hands = world_->try_get<equipment_component>(fighter)) {
        world_->system<strike_system>().fit(hands->get_item_entity(hand_side::right), fighter);
    }
}

auto sword_moves_system::as_move_set() -> move_set {
    return {
        .item   = item_kind::sword,
        .arms   = loadout::melee,
        .grant  = [this](ecs::entity fighter, const move_table& moves) { grant(fighter, moves.sword); },
        .revoke = [this](ecs::entity fighter) { revoke(fighter); },
        .offer  = [this](ecs::entity fighter, ability_states& offered) {
            const auto* state = world_->try_get<sword_moves_component>(fighter);
            if (state == nullptr) {
                return;
            }
            if (state->moves_.whirls) {
                offer(offered, ability_id::whirl, tuning_.whirl_cost);
            }
            if (state->moves_.pommels) {
                offer(offered, ability_id::pommel, tuning_.pommel_cost);
            }
        },
    };
}

auto sword_moves_system::revoke(
    ecs::entity fighter
) -> void {
    if (auto* tell = world_->try_get<combat_tell_component>(fighter)) {
        *tell = {};
    }
    if (auto* orders = world_->try_get<body_orders_component>(fighter)) {
        orders->claim(system_name, false);
    }
    const auto* state = world_->try_get<sword_moves_component>(fighter);
    if (state == nullptr) {
        return;
    }
    const auto& layers = world_->get<ecs::animation_player_component>(fighter);
    if (state->charge_frozen_ && layers.has_layer(humanoid_action_layer) &&
        layers.get_layer(humanoid_action_layer).is_active()) {
        world_->system<ecs::animation_system>()
            .modify_player(fighter)
            .layer(humanoid_action_layer)
            .set_playback_speed(1.0f);
    }
    world_->modify(fighter).without<sword_moves_component>();

    const auto machines = world_->system<ecs::animation_fsm_system>().modify(fighter);
    machines.set_parameter("charging", 0.0f);
    machines.set_parameter("whirl_phase", 0.0f);
}

auto sword_moves_system::read_events_(
    sword_moves_component& state, const ecs::animation_player_component& layers
) -> void {
    for (const auto& event : layers.get_fired_events()) {
        if (event.layer != humanoid_action_layer) {
            continue;
        }

        if (event.name == "control.lock") {
            state.swing_started_ = true;
        } else if (event.name == "control.unlock") {
            end_swing_(state);
        } else if (event.name == "move.start" && state.swinging_) {
            state.lunging_       = true;
            state.lunged_        = true;
            state.lunge_seconds_ = 0.0f;
        } else if (event.name == "move.end") {
            state.lunging_ = false;
        } else if (event.name == "hit.start" && state.swinging_) {
            state.hit_window_ = true;
            state.hit_opened_ = true;
            if (state.strike_ == strike_kind::whirl && state.whirl_spin_elapsed_ < 0.0f) {
                state.whirl_spin_elapsed_ = 0.0f;
            }
        } else if (event.name == "charge.ready" && state.charging_) {
            state.charge_heard_ = true;
        } else if (event.name == "hit.end") {
            state.hit_window_ = false;
        } else if (event.name == "cancel.ok" && state.swinging_) {
            state.cancel_open_ = true;
        }
    }
}

auto sword_moves_system::end_swing_(
    sword_moves_component& state
) -> void {
    state.swinging_     = false;
    state.lunging_      = false;
    state.hit_window_   = false;
    state.cancel_open_  = false;
    state.charge_watch_ = false;
    state.strike_       = strike_kind::none;
}

auto sword_moves_system::drop_charge_(
    sword_moves_component& state
) -> void {
    state.charge_watch_ = false;
    state.charging_     = false;
    state.charge_ready_ = false;
    state.charge_heard_ = false;
}

auto sword_moves_system::spin_whirl_(
    sword_moves_component& state, float32 delta_time
) const -> void {
    if (state.strike_ != strike_kind::whirl) {
        state.whirl_phase_ = whirl_phase::none;
        if (state.whirl_spin_elapsed_ >= 0.0f) {
            state.whirl_spin_elapsed_ = -1.0f;
            state.whirl_turn_         = wrapped_radians(state.whirl_turn_);
        }
    }

    if (state.whirl_spin_elapsed_ < 0.0f) {
        const float32 follow = tuning_.whirl_settle_seconds > 0.0f
            ? 1.0f - std::exp(-delta_time / tuning_.whirl_settle_seconds)
            : 1.0f;
        state.whirl_turn_ -= state.whirl_turn_ * follow;
        return;
    }

    const float32 rate    = std::max(tuning_.attack_playback_rate, math::epsilon);
    const float32 turns   = std::max(std::round(tuning_.whirl_turns), 1.0f);
    const float32 gather  = std::max(tuning_.whirl_gather_seconds, 0.0f) / rate;
    const float32 brake   = std::max(tuning_.whirl_brake_seconds, 0.0f) / rate;
    const float32 ramps   = (gather + brake) * 0.5f;
    const float32 cruise  = std::max((turns * tuning_.whirl_turn_seconds / rate) - ramps, 0.0f);
    const float32 at_full = std::max(cruise + ramps, math::epsilon);
    const float32 pace    = turns / at_full;

    state.whirl_spin_elapsed_ += delta_time;
    const float32 elapsed = state.whirl_spin_elapsed_;
    const float32 total   = gather + cruise + brake;
    if (elapsed >= total) {
        state.whirl_spin_elapsed_ = -1.0f;
        state.whirl_turn_         = 0.0f;
        state.whirl_phase_        = whirl_phase::braking;
        return;
    }

    float32 turned_so_far = 0.0f;
    if (elapsed < gather) {
        turned_so_far      = pace * elapsed * elapsed / (2.0f * gather);
        state.whirl_phase_ = whirl_phase::gathering;
    } else if (elapsed < gather + cruise) {
        turned_so_far      = pace * ((gather * 0.5f) + (elapsed - gather));
        state.whirl_phase_ = whirl_phase::spinning;
    } else {
        const float32 left = total - elapsed;
        turned_so_far      = turns - (pace * left * left / (2.0f * brake));
        state.whirl_phase_ = whirl_phase::braking;
    }
    state.whirl_turn_ = -2.0f * std::numbers::pi_v<float32> * turned_so_far;
}

namespace {

// см. docs/ENGINE.md#заряженный-удар-и-способности-меча
auto whirl_turn_of(const sword_moves_component& state) -> uint32 {
    if (state.get_strike() != strike_kind::whirl) {
        return 0;
    }
    const float32 turns = std::abs(state.get_whirl_turn_degrees()) / 360.0f;
    const auto begun    = static_cast<uint32>(std::max(std::ceil(turns), 1.0f)) - 1;
    return std::min(begun, swings_per_strike - 1);
}

}  // namespace

auto sword_moves_system::weight_of_(
    const sword_moves_component& state
) const -> strike_weight {
    switch (state.strike_) {
        case strike_kind::overhead:
            return {
                .multiplier = tuning_.overhead_multiplier,
                .power      = strike_power::light,
                .recoils    = true,
            };
        case strike_kind::heavy:
            return {.multiplier = tuning_.heavy_multiplier, .power = strike_power::heavy};
        case strike_kind::whirl:
            return {
                .multiplier = tuning_.whirl_multiplier,
                .power      = strike_power::light,
                .push       = static_cast<float32>(whirl_turn_of(state)) + 1.0f >= tuning_.whirl_turns
                    ? tuning_.whirl_push
                    : 0.0f,
            };
        case strike_kind::pommel:
            return {
                .multiplier = tuning_.pommel_multiplier,
                .power      = strike_power::heavy,
                .recoils    = true,
                .stun_seconds = tuning_.pommel_stun_seconds,
                .manner     = strike_manner::blunt,
            };
        case strike_kind::telegraphed_heavy:
            return {.multiplier = tuning_.telegraphed_heavy_multiplier, .power = strike_power::heavy};
        case strike_kind::none:
        case strike_kind::light:
        case strike_kind::telegraphed:
            break;
    }
    const std::size_t step = state.chain_step_ > 0 ? state.chain_step_ - 1 : 0;
    return {
        .multiplier = tuning_.chain_multipliers[std::min(step, tuning_.chain_multipliers.size() - 1)],
        .power      = strike_power::light,
        .push       = state.chain_step_ >= chain_length ? tuning_.finisher_push : 0.0f,
        .recoils    = true,
        .manner     = state.chain_step_ >= chain_length ? strike_manner::thrust : strike_manner::slash,
    };
}

auto sword_moves_system::update(
    float32 delta_time
) -> void {
    auto& machines = world_->system<ecs::animation_fsm_system>();
    auto& bodies   = world_->system<humanoid_system>();

    warnings_.clear();
    const auto blows = world_->tick_events<blow_outcome>(blow_cursor_);

    world_->for_each<sword_moves_component, body_status_component, control_component>(
        [&](ecs::entity ent, sword_moves_component& state, const body_status_component& body,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            const auto& body_tuning = bodies.tuning();
            const auto& frame       = input.get_frame();
            const auto& moves       = state.moves_;
            const auto note_presses = [&] {
                if (frame.was_pressed(input_action::attack)) {
                    state.attack_buffered_ = body_tuning.input_buffer_seconds;
                }
                if (moves.telegraphs && frame.was_pressed(input_action::ability_1)) {
                    state.heavy_buffered_ = body_tuning.input_buffer_seconds;
                } else if (moves.whirls && frame.was_pressed(ability_def_of(ability_id::whirl).action())) {
                    state.whirl_buffered_ = body_tuning.input_buffer_seconds;
                }
                if (moves.pommels && frame.was_pressed(ability_def_of(ability_id::pommel).action())) {
                    state.pommel_buffered_ = body_tuning.input_buffer_seconds;
                }
            };
            if (body.is_frozen()) {
                note_presses();
                return;
            }

            const auto heading = heading_of(frame);

            const auto& layers = world_->get<ecs::animation_player_component>(ent);
            const bool action_playing = layers.has_layer(humanoid_action_layer) &&
                layers.get_layer(humanoid_action_layer).is_active();
            const auto set_action_speed = [&](float32 speed) {
                if (action_playing) {
                    world_->system<ecs::animation_system>()
                        .modify_player(ent)
                        .layer(humanoid_action_layer)
                        .set_playback_speed(speed);
                }
            };

            read_events_(state, layers);
            if (state.swinging_) {
                state.swing_started_ = state.swing_started_ || action_playing;
                const bool clip_gone = state.swing_started_ && !action_playing;
                if (clip_gone || state.swing_seconds_ > longest_swing_seconds) {
                    end_swing_(state);
                }
            }

            const auto forget_presses = [&] {
                state.attack_buffered_ = -1.0f;
                state.whirl_buffered_  = -1.0f;
                state.pommel_buffered_ = -1.0f;
                state.heavy_buffered_  = -1.0f;
            };
            if (body.is_struck()) {
                end_swing_(state);
                drop_charge_(state);
                forget_presses();
            }

            // см. docs/ENGINE.md#блок-и-парирование
            for (const auto& outcome : blows) {
                if (outcome.attacker != ent || !outcome.recoils || outcome.ranged) {
                    continue;
                }
                end_swing_(state);
                drop_charge_(state);
                forget_presses();
                state.chain_step_  = 0;
                state.recoil_left_ = tuning_.recoil_seconds;
                ++state.recoil_count_;
                machines.modify(ent).fire_trigger("recoil");
            }
            state.recoil_left_ = std::max(state.recoil_left_ - delta_time, 0.0f);

            note_presses();

            const auto* dodge  = world_->try_get<dodge_component>(ent);
            const bool dodging = dodge != nullptr && dodge->is_mid_dodge();
            if (dodge != nullptr && dodge->has_just_started()) {
                forget_presses();
                end_swing_(state);
                drop_charge_(state);
            }

            const bool locked      = body.is_body_locked();
            auto& orders           = world_->get<body_orders_component>(ent);
            const bool held_elsewhere = orders.held_by_other(system_name);
            const bool attack_held = frame.is_held(input_action::attack);
            const bool grounded = world_->get<locomotion_component>(ent).get_air_state() == air_state::ground;

            const auto begin_strike = [&](strike_kind kind) {
                state.attack_buffered_ = -1.0f;
                state.cancel_open_     = false;
                ++state.swing_count_;
                state.attack_facing_ = heading.forward;
                state.swinging_      = true;
                state.swing_started_ = false;
                state.swing_seconds_ = 0.0f;
                state.lunging_       = false;
                state.lunged_        = false;
                state.hit_window_    = false;
                state.hit_opened_    = false;
                state.charge_watch_  = false;
                state.strike_        = kind;
            };

            if (state.charging_ && (dodging || locked)) {
                drop_charge_(state);
            }
            if (state.charge_watch_) {
                state.charge_seconds_ += delta_time;
                if (!attack_held || !state.swinging_) {
                    state.charge_watch_ = false;
                } else if (state.charge_seconds_ >= tuning_.charge_decide_seconds) {
                    end_swing_(state);
                    state.attack_buffered_ = -1.0f;
                    state.charging_        = true;
                    state.charge_ready_    = false;
                    state.charge_heard_    = false;
                    ++state.charge_count_;
                }
            } else if (state.charging_) {
                state.charge_seconds_ += delta_time;
                state.charge_ready_ = state.charge_ready_ || state.charge_heard_ ||
                    state.charge_seconds_ >= tuning_.charge_full_seconds;
                if (action_playing) {
                    set_action_speed(state.charge_heard_ ? 0.0f : 1.0f);
                    state.charge_frozen_ = state.charge_heard_;
                }
                if (!attack_held) {
                    const bool heavy = state.charge_ready_;
                    drop_charge_(state);
                    state.chain_step_ = 0;
                    begin_strike(heavy ? strike_kind::heavy : strike_kind::overhead);
                    state.heavy_strike_count_ += heavy ? 1 : 0;
                }
            }

            if (!state.charging_ && state.charge_frozen_) {
                state.charge_frozen_ = false;
                set_action_speed(1.0f);
            }

            const bool strike_allowed = !dodging && !locked && !state.charging_ && !held_elsewhere &&
                state.recoil_left_ <= 0.0f && (!state.swinging_ || state.cancel_open_);
            const bool ability_allowed = strike_allowed && grounded;
            // см. docs/ENGINE.md#ресурс-и-откаты
            auto& resources     = world_->system<resource_system>();
            const auto paid_for = [&](float32& buffered, ability_slot slot, float32 cost, float32 wait) {
                if (buffered < 0.0f || !ability_allowed) {
                    return false;
                }
                if (resources.pay(ent, slot, cost, wait)) {
                    return true;
                }
                buffered = -1.0f;
                ++state.refused_count_;
                return false;
            };
            const bool whirls = paid_for(
                state.whirl_buffered_, ability_def_of(ability_id::whirl).slot, tuning_.whirl_cost,
                tuning_.whirl_cooldown_seconds
            );
            const bool pommels = !whirls && paid_for(
                state.pommel_buffered_, ability_def_of(ability_id::pommel).slot, tuning_.pommel_cost,
                tuning_.pommel_cooldown_seconds
            );
            // см. docs/ENGINE.md#таблица-приёмов
            if (moves.telegraphs && state.heavy_buffered_ >= 0.0f && ability_allowed) {
                state.heavy_buffered_ = -1.0f;
                state.chain_step_     = 0;
                begin_strike(strike_kind::telegraphed_heavy);
                ++state.heavy_strike_count_;
                machines.modify(ent).fire_trigger("enemy_heavy");
            } else if (moves.telegraphs && state.attack_buffered_ >= 0.0f && strike_allowed) {
                const bool chaining = moves.chains && state.chain_step_ > 0 &&
                    state.chain_step_ < telegraphed_chain_length &&
                    (state.swinging_ || state.since_swing_seconds_ <= tuning_.chain_reset_seconds);
                state.chain_step_ = chaining ? state.chain_step_ + 1 : 1;
                begin_strike(strike_kind::telegraphed);
                machines.modify(ent).set_parameter(
                    "attack_chain", static_cast<float32>(state.chain_step_)
                );
                machines.modify(ent).fire_trigger("enemy_attack");
            } else if (whirls) {
                state.whirl_buffered_  = -1.0f;
                state.pommel_buffered_ = -1.0f;
                state.chain_step_      = 0;
                begin_strike(strike_kind::whirl);
                state.whirl_phase_        = whirl_phase::gathering;
                state.whirl_spin_elapsed_ = -1.0f;
                state.whirl_turn_         = wrapped_radians(state.whirl_turn_);
                ++state.whirl_count_;
                machines.modify(ent).fire_trigger("whirl");
            } else if (pommels) {
                state.pommel_buffered_ = -1.0f;
                state.chain_step_      = 0;
                begin_strike(strike_kind::pommel);
                ++state.pommel_count_;
                machines.modify(ent).fire_trigger("pommel");
            } else if (state.attack_buffered_ >= 0.0f && strike_allowed) {
                const bool chaining = moves.chains && (state.swinging_ ||
                    state.since_swing_seconds_ <= tuning_.chain_reset_seconds);
                state.chain_step_ =
                    chaining && state.chain_step_ < chain_length ? state.chain_step_ + 1 : 1;
                begin_strike(strike_kind::light);
                state.charge_watch_   = moves.charges && state.chain_step_ == 1 && attack_held;
                state.charge_seconds_ = 0.0f;
                machines.modify(ent).set_parameter(
                    "attack_chain", static_cast<float32>(state.chain_step_)
                );
                machines.modify(ent).fire_trigger("attack");
            }
            const bool striking_overhead = state.swinging_ &&
                (state.strike_ == strike_kind::overhead || state.strike_ == strike_kind::heavy);
            machines.modify(ent).set_parameter(
                "charging", state.charging_ ? 1.0f : striking_overhead ? 2.0f : 0.0f
            );
            machines.modify(ent).set_parameter(
                "whirl_phase", static_cast<float32>(std::to_underlying(state.whirl_phase_))
            );
            state.since_swing_seconds_ = state.swinging_ ? 0.0f : state.since_swing_seconds_ + delta_time;

            orders.stance    = orders.stance || state.charging_;
            orders.striking  = orders.striking || state.swinging_;
            orders.busy      = orders.busy || state.swinging_ || state.charging_ || state.recoil_left_ > 0.0f;
            orders.committed = orders.committed || state.hit_window_;
            orders.claim(system_name, state.swinging_ || state.charging_);

            const vec3f still{0.0f, 0.0f, 0.0f};
            if (dodging) {
            } else if (state.charging_) {
                state.attack_facing_ = heading.forward;
                const float32 pace   = grounded
                    ? stance_pace(body_tuning, heading.move_dir, heading.forward, heading.right) *
                        tuning_.charge_move_scale
                    : 1.0f;
                orders.offer_drive({
                    .move_input              = heading.moving ? heading.move_dir * pace : still,
                    .acceleration_seconds    = body_tuning.acceleration_seconds,
                    .deceleration_seconds    = body_tuning.deceleration_seconds,
                    .turn_degrees_per_second = body_tuning.guard_turn_degrees_per_second,
                    .facing                  = heading.forward,
                });
            } else if (state.swinging_ && state.strike_ == strike_kind::whirl) {
                orders.offer_drive({
                    .move_input = heading.moving ? heading.move_dir * tuning_.whirl_move_scale : still,
                    .acceleration_seconds    = body_tuning.acceleration_seconds,
                    .deceleration_seconds    = body_tuning.deceleration_seconds,
                    .turn_degrees_per_second = body_tuning.attack_turn_degrees_per_second,
                    .facing                  = state.attack_facing_,
                });

                if (state.whirl_spin_elapsed_ < 0.0f) {
                    state.swing_seconds_ += delta_time;
                }
                set_action_speed(tuning_.attack_playback_rate);
            } else if (state.swinging_) {
                const float32 lunge = state.lunging_
                    ? lunge_speed(
                          tuning_, lunge_reach(tuning_, state.strike_, state.chain_step_),
                          state.lunge_seconds_ + delta_time * 0.5f
                      )
                    : 0.0f;
                const float32 move_speed =
                    world_->get<ecs::character_controller_component>(ent).get_move_speed();
                orders.offer_drive({
                    .move_input              = state.attack_facing_ * (lunge / move_speed),
                    .acceleration_seconds    = 0.0f,
                    .deceleration_seconds    = state.lunged_ ? 0.0f : body_tuning.deceleration_seconds,
                    .turn_degrees_per_second = body_tuning.attack_turn_degrees_per_second,
                    .facing                  = state.attack_facing_,
                });

                state.swing_seconds_ += delta_time;
                if (state.lunging_) {
                    state.lunge_seconds_ += delta_time;
                    state.lunging_ = state.lunge_seconds_ < lunge_travel_seconds(tuning_);
                }
                set_action_speed(tuning_.attack_playback_rate);
            }

            age_input_buffer(state.attack_buffered_, delta_time);
            age_input_buffer(state.whirl_buffered_, delta_time);
            age_input_buffer(state.pommel_buffered_, delta_time);
            age_input_buffer(state.heavy_buffered_, delta_time);

            spin_whirl_(state, delta_time);
            orders.spin_radians = state.whirl_turn_;

            if (const auto* hands = world_->try_get<equipment_component>(ent)) {
                const auto blade = hands->get_item_entity(hand_side::right);
                const bool warns = state.swinging_ && !state.hit_opened_ &&
                    state.strike_ == strike_kind::telegraphed_heavy;
                if (warns != state.warning_) {
                    state.warning_ = warns;
                    warnings_.push_back({blade, warns});
                }
                world_->system<strike_system>().swing(
                    blade, state.hit_window_,
                    state.swing_count_ * swings_per_strike + whirl_turn_of(state), weight_of_(state),
                    state.strike_ == strike_kind::pommel ? pommel_box_name : blade_box_name
                );
            }
        }
    );

    auto& models = world_->system<ecs::model_system>();
    for (const auto& warned : warnings_) {
        if (warned.blade.is_valid()) {
            models.flash(warned.blade, tuning_.warning_color, warned.lit ? 1.0f : 0.0f);
        }
    }

    // см. docs/ENGINE.md#что-видно-со-стороны
    constexpr uint32 charge_ids = 0x20000000U;
    world_->for_each<sword_moves_component, combat_tell_component, control_component>(
        [&](ecs::entity, const sword_moves_component& state, combat_tell_component& tell,
            const control_component& input) {
            tell = {.id = state.get_swing_count() + 1, .warning = state.is_warning()};
            if (state.is_charging()) {
                tell.kind = threat_kind::charge;
                tell.aim  = input.get_frame().look_forward_flat();
                tell.id   = charge_ids + state.get_charge_count();
            } else if (state.is_swinging() && !state.can_cancel()) {
                tell.kind = threat_kind::strike;
                tell.aim  = state.get_attack_direction();
            }
        }
    );
}

}  // namespace vw::game
