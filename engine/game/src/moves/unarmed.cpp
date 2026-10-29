module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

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
    if (auto* tell = world_->try_edit<combat_tell_component>(fighter)) {
        *tell = {};
    }
    if (auto* orders = world_->try_edit<body_orders_component>(fighter)) {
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

// см. docs/ENGINE.md#без-оружия
auto unarmed_moves_system::update(
    float32 delta_time
) -> void {
    auto& strikes    = world_->system<strike_system>();
    const auto blows = world_->tick_events<blow_outcome>(blow_cursor_);

    world_->for_each<ecs::edit<unarmed_moves_component>, control_component>(
        [&](ecs::entity ent, unarmed_moves_component& state, const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            const move_context ctx = move_context_of(*world_, ent, input);
            const auto& frame      = *ctx.frame;
            const auto remember    = [&] {
                if (frame.was_pressed(input_action::attack)) {
                    state.attack_buffered_.hold(ctx.drive->input_buffer_seconds);
                }
            };
            if (ctx.status->is_frozen()) {
                remember();
                return;
            }

            for (const auto& event : world_->get<ecs::animation_events_component>(ent).fired) {
                if (event.layer == humanoid_action_layer) {
                    state.swing_.hear(event.name);
                }
            }
            if (state.swing_.outlived(ctx.action_playing)) {
                state.swing_.end();
            }

            if (ctx.status->is_struck()) {
                state.swing_.end();
                state.attack_buffered_.forget();
            }
            for (const auto& outcome : blows) {
                if (outcome.attacker != ent || !outcome.recoils || outcome.ranged) {
                    continue;
                }
                state.swing_.end();
                state.attack_buffered_.forget();
                state.chain_step_  = 0;
                state.recoil_left_ = tuning_.recoil_seconds;
                ++state.recoil_count_;
                world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("recoil");
            }
            state.recoil_left_ = std::max(state.recoil_left_ - delta_time, 0.0f);

            remember();
            if (ctx.dodge_started) {
                state.swing_.end();
                state.attack_buffered_.forget();
            }

            auto& orders       = *ctx.orders;
            const bool allowed = !ctx.dodging && !ctx.status->is_body_locked() && state.recoil_left_ <= 0.0f &&
                !orders.held_by_other(system_name) && (!state.swing_.swinging || state.swing_.cancel_open);
            if (state.attack_buffered_.is_waiting() && allowed) {
                const bool chaining = state.swing_.swinging ||
                    state.since_swing_seconds_ <= tuning_.chain_reset_seconds;
                state.chain_step_ =
                    chaining && state.chain_step_ < chain_length ? state.chain_step_ + 1 : 1;
                state.attack_buffered_.forget();
                state.swing_.begin();
                state.attack_facing_ = ctx.heading.forward;
                ++state.swing_count_;
                world_->edit<ecs::animation_fsm_component>(ent).set_parameter(
                    "punch_chain", static_cast<float32>(state.chain_step_)
                );
                world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("punch");
            }
            state.since_swing_seconds_ =
                state.swing_.swinging ? 0.0f : state.since_swing_seconds_ + delta_time;

            orders.striking  = orders.striking || state.swing_.swinging;
            orders.busy      = orders.busy || state.swing_.swinging || state.recoil_left_ > 0.0f;
            orders.committed = orders.committed || state.swing_.hit_window;
            orders.claim(system_name, state.swing_.swinging);
            if (state.swing_.swinging && !ctx.dodging) {
                orders.offer_drive({
                    .move_input              = {0.0f, 0.0f, 0.0f},
                    .acceleration_seconds    = 0.0f,
                    .deceleration_seconds    = ctx.drive->deceleration_seconds,
                    .turn_degrees_per_second = ctx.drive->attack_turn_degrees_per_second,
                    .facing                  = state.attack_facing_,
                });
                state.swing_.seconds += delta_time;
            }

            state.attack_buffered_.age(delta_time);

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
                rig.get_hand_right(), state.swing_.hit_window && !with_left, state.swing_count_, weight,
                fist_box_name
            );
            strikes.swing(
                rig.get_hand_left(), state.swing_.hit_window && with_left, state.swing_count_, weight,
                fist_box_name
            );
        }
    );

    // см. docs/ENGINE.md#что-видно-со-стороны
    constexpr uint32 fist_ids = 0x10000000U;
    world_->for_each<unarmed_moves_component, ecs::edit<combat_tell_component>, control_component>(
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
