module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

constexpr float32 longest_swing_seconds = 2.0f;
constexpr uint32 chain_length           = 2;

}  // namespace

unarmed_moves_system::unarmed_moves_system(
    ecs::world& w
)
    : world_{&w} {}

auto unarmed_moves_system::grant(
    ecs::entity fighter
) -> void {
    const auto* body = world_->try_get<humanoid_rig_component>(fighter);
    if (body == nullptr) {
        return;
    }
    if (!world_->has<unarmed_moves_component>(fighter)) {
        world_->modify(fighter).with<unarmed_moves_component>();
    }
    if (!world_->has<combat_tell_component>(fighter)) {
        world_->modify(fighter).with<combat_tell_component>();
    }
    auto& strikes = world_->system<strike_system>();
    strikes.fit(body->get_hand_right(), fighter);
    strikes.fit(body->get_hand_left(), fighter);
}

auto unarmed_moves_system::revoke(
    ecs::entity fighter
) -> void {
    if (auto* tell = world_->try_get<combat_tell_component>(fighter)) {
        *tell = {};
    }
    if (auto* orders = world_->try_get<body_orders_component>(fighter)) {
        orders->claim(system_name, false);
    }
    if (!world_->has<unarmed_moves_component>(fighter)) {
        return;
    }
    world_->modify(fighter).without<unarmed_moves_component>();
    if (const auto* body = world_->try_get<humanoid_rig_component>(fighter)) {
        for (const ecs::entity hand : {body->get_hand_right(), body->get_hand_left()}) {
            if (hand.is_valid() && world_->has<strike_component>(hand)) {
                world_->modify(hand).without<strike_component>();
            }
        }
    }
}

auto unarmed_moves_system::as_move_set() -> move_set {
    return {
        .item   = item_kind::none,
        .arms   = loadout::unarmed,
        .grant  = [this](ecs::entity fighter, const move_table&) { grant(fighter); },
        .revoke = [this](ecs::entity fighter) { revoke(fighter); },
    };
}

auto unarmed_moves_system::end_swing_(
    unarmed_moves_component& state
) -> void {
    state.swinging_    = false;
    state.hit_window_  = false;
    state.cancel_open_ = false;
}

// см. docs/ENGINE.md#без-оружия
auto unarmed_moves_system::update(
    float32 delta_time
) -> void {
    auto& machines   = world_->system<ecs::animation_fsm_system>();
    auto& bodies     = world_->system<body_drive_system>();
    auto& strikes    = world_->system<strike_system>();
    const auto blows = world_->tick_events<blow_outcome>(blow_cursor_);

    world_->for_each<unarmed_moves_component, body_status_component, control_component>(
        [&](ecs::entity ent, unarmed_moves_component& state, const body_status_component& body,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            const auto& body_tuning = bodies.tuning();
            const auto& frame       = input.get_frame();
            if (body.is_frozen()) {
                if (frame.was_pressed(input_action::attack)) {
                    state.attack_buffered_ = body_tuning.input_buffer_seconds;
                }
                return;
            }

            const auto& layers = world_->get<ecs::animation_player_component>(ent);
            const bool action_playing = layers.has_layer(humanoid_action_layer) &&
                layers.get_layer(humanoid_action_layer).is_active();

            for (const auto& event : layers.get_fired_events()) {
                if (event.layer != humanoid_action_layer) {
                    continue;
                }
                if (event.name == "control.lock") {
                    state.swing_started_ = true;
                } else if (event.name == "control.unlock") {
                    end_swing_(state);
                } else if (event.name == "hit.start" && state.swinging_) {
                    state.hit_window_ = true;
                } else if (event.name == "hit.end") {
                    state.hit_window_ = false;
                } else if (event.name == "cancel.ok" && state.swinging_) {
                    state.cancel_open_ = true;
                }
            }
            if (state.swinging_) {
                state.swing_started_ = state.swing_started_ || action_playing;
                const bool clip_gone = state.swing_started_ && !action_playing;
                if (clip_gone || state.swing_seconds_ > longest_swing_seconds) {
                    end_swing_(state);
                }
            }

            if (body.is_struck()) {
                end_swing_(state);
                state.attack_buffered_ = -1.0f;
            }
            for (const auto& outcome : blows) {
                if (outcome.attacker != ent || !outcome.recoils || outcome.ranged) {
                    continue;
                }
                end_swing_(state);
                state.attack_buffered_ = -1.0f;
                state.chain_step_      = 0;
                state.recoil_left_     = tuning_.recoil_seconds;
                ++state.recoil_count_;
                machines.modify(ent).fire_trigger("recoil");
            }
            state.recoil_left_ = std::max(state.recoil_left_ - delta_time, 0.0f);

            if (frame.was_pressed(input_action::attack)) {
                state.attack_buffered_ = body_tuning.input_buffer_seconds;
            }

            const auto* dodge  = world_->try_get<dodge_component>(ent);
            const bool dodging = dodge != nullptr && dodge->is_mid_dodge();
            if (dodge != nullptr && dodge->has_just_started()) {
                end_swing_(state);
                state.attack_buffered_ = -1.0f;
            }

            auto& orders       = world_->get<body_orders_component>(ent);
            const bool allowed = !dodging && !body.is_body_locked() && state.recoil_left_ <= 0.0f &&
                !orders.held_by_other(system_name) && (!state.swinging_ || state.cancel_open_);
            if (state.attack_buffered_ >= 0.0f && allowed) {
                const bool chaining = state.swinging_ ||
                    state.since_swing_seconds_ <= tuning_.chain_reset_seconds;
                state.chain_step_ =
                    chaining && state.chain_step_ < chain_length ? state.chain_step_ + 1 : 1;
                state.attack_buffered_ = -1.0f;
                state.cancel_open_     = false;
                state.hit_window_      = false;
                state.swinging_        = true;
                state.swing_started_   = false;
                state.swing_seconds_   = 0.0f;
                state.attack_facing_   = heading_of(frame).forward;
                ++state.swing_count_;
                machines.modify(ent).set_parameter(
                    "punch_chain", static_cast<float32>(state.chain_step_)
                );
                machines.modify(ent).fire_trigger("punch");
            }
            state.since_swing_seconds_ =
                state.swinging_ ? 0.0f : state.since_swing_seconds_ + delta_time;

            orders.striking  = orders.striking || state.swinging_;
            orders.busy      = orders.busy || state.swinging_ || state.recoil_left_ > 0.0f;
            orders.committed = orders.committed || state.hit_window_;
            orders.claim(system_name, state.swinging_);
            if (state.swinging_ && !dodging) {
                orders.offer_drive({
                    .move_input              = {0.0f, 0.0f, 0.0f},
                    .acceleration_seconds    = 0.0f,
                    .deceleration_seconds    = body_tuning.deceleration_seconds,
                    .turn_degrees_per_second = body_tuning.attack_turn_degrees_per_second,
                    .facing                  = state.attack_facing_,
                });
                state.swing_seconds_ += delta_time;
            }

            age_input_buffer(state.attack_buffered_, delta_time);

            const bool with_left = state.chain_step_ == chain_length;
            const auto& rig      = world_->get<humanoid_rig_component>(ent);
            const strike_weight weight{
                .multiplier = tuning_.multiplier,
                .power      = strike_power::light,
                .recoils    = true,
                .unarmed    = true,
                .manner     = strike_manner::blunt,
            };
            strikes.swing(
                rig.get_hand_right(), state.hit_window_ && !with_left, state.swing_count_, weight,
                fist_box_name
            );
            strikes.swing(
                rig.get_hand_left(), state.hit_window_ && with_left, state.swing_count_, weight,
                fist_box_name
            );
        }
    );

    // см. docs/ENGINE.md#что-видно-со-стороны
    constexpr uint32 fist_ids = 0x10000000U;
    world_->for_each<unarmed_moves_component, combat_tell_component, control_component>(
        [&](ecs::entity, const unarmed_moves_component& state, combat_tell_component& tell,
            const control_component& input) {
            tell = {};
            if (state.is_swinging() && !state.can_cancel()) {
                tell.kind = threat_kind::strike;
                tell.aim  = input.get_frame().look_forward_flat();
                tell.id   = fist_ids + state.get_swing_count();
            }
        }
    );
}

}  // namespace vw::game
