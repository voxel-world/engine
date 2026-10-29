module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

shield_moves_system::shield_moves_system(
    ecs::world& w
)
    : world_{&w} {}

auto shield_moves_system::grant(
    ecs::entity fighter, const shield_table& moves
) -> void {
    if (!world_->has<shield_moves_component>(fighter)) {
        world_->modify(fighter).with<shield_moves_component>();
    }
    world_->edit<shield_moves_component>(fighter).moves_ = moves;
    world_->system<combat_system>().shield(fighter, moves.block, moves.guard, moves.parries);
    if (const auto* hands = world_->try_get<equipment_component>(fighter)) {
        const ecs::entity plate = hands->get_item_entity(hand_side::left);
        world_->modify(plate).with(hurtbox_component{fighter, body_zone::shield, hurtbox_shape::authored});
        world_->system<strike_system>().fit(plate, fighter);
    }
}

auto shield_moves_system::revoke(
    ecs::entity fighter
) -> void {
    world_->system<combat_system>().unshield(fighter);
    if (auto* orders = world_->try_edit<body_orders_component>(fighter)) {
        orders->claim(system_name, false);
    }
    if (!world_->has<shield_moves_component>(fighter)) {
        return;
    }
    world_->modify(fighter).without<shield_moves_component>();
    world_->edit<ecs::animation_fsm_component>(fighter).set_parameter("block", 0.0f);
}

auto shield_moves_system::as_move_set() -> move_set {
    return {
        .item   = item_kind::shield,
        .arms   = loadout::melee,
        .grant  = [this](ecs::entity fighter, const move_table& moves) { grant(fighter, moves.shield); },
        .revoke = [this](ecs::entity fighter) { revoke(fighter); },
        .offer  = [this](ecs::entity fighter, ability_states& offered) {
            const auto* state = world_->try_get<shield_moves_component>(fighter);
            if (state != nullptr && state->moves_.charges) {
                offer(offered, ability_id::charge, -tuning_.charge_gain);
            }
        },
    };
}

// см. docs/ENGINE.md#удар-по-персонажу-и-смерть
auto shield_moves_system::break_guard(
    ecs::entity fighter
) -> bool {
    auto* state = world_->try_edit<shield_moves_component>(fighter);
    if (state == nullptr || !state->guarding_) {
        return false;
    }
    if (!world_->system<combat_system>().break_guard(fighter)) {
        return false;
    }
    state            = world_->try_edit<shield_moves_component>(fighter);
    state->guarding_ = false;
    ++state->guard_breaks_;
    return true;
}

auto shield_moves_system::update(
    float32 delta_time
) -> void {
    auto& combat     = world_->system<combat_system>();
    auto& strikes    = world_->system<strike_system>();
    auto& resources  = world_->system<resource_system>();
    const auto blows = world_->tick_events<blow_outcome>(blow_cursor_);

    world_->for_each<ecs::edit<shield_moves_component>, control_component>(
        [&](ecs::entity ent, shield_moves_component& state, const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }
            const move_context ctx = move_context_of(*world_, ent, input);
            const auto& body       = *ctx.status;

            for (const auto& outcome : blows) {
                if (outcome.target != ent) {
                    continue;
                }
                if (outcome.result == blow_result::blocked || outcome.result == blow_result::parried) {
                    ++state.blocked_hits_;
                    world_->edit<ecs::animation_fsm_component>(ent).fire_trigger(
                        outcome.result == blow_result::parried ? "parry" : "block_impact"
                    );
                } else if (outcome.result == blow_result::guard_broken) {
                    ++state.guard_breaks_;
                }
            }
            const auto& frame = *ctx.frame;
            if (state.moves_.charges && frame.was_pressed(ability_def_of(ability_id::charge).action())) {
                state.charge_buffered_.hold(ctx.drive->input_buffer_seconds);
            }
            if (body.is_frozen()) {
                return;
            }

            const bool on_feet   = !ctx.dodging && !ctx.moving->has_leapt() && !body.is_dead();
            const auto* guard    = world_->try_get<guard_component>(ent);
            const bool shield_up = frame.is_held(input_action::block) && !state.charging_ &&
                (guard == nullptr || !guard->is_broken());

            auto& orders = *ctx.orders;

            // см. docs/ENGINE.md#новые-способности
            const auto* hands = world_->try_get<equipment_component>(ent);
            const auto plate  = hands != nullptr ? hands->get_item_entity(hand_side::left) : ecs::invalid_entity;
            if (state.charging_) {
                const bool met = std::ranges::any_of(blows, [&](const blow_outcome& outcome) {
                    return outcome.attacker == ent && !outcome.ranged;
                });
                if (met) {
                    resources.give(ent, tuning_.charge_hit_gain);
                }
                if (met || body.is_struck() || !on_feet) {
                    state.charging_ = false;
                }
            }
            const bool may_charge = on_feet && !body.is_body_locked() && !state.charging_ &&
                !orders.held_by_other(system_name) && ctx.grounded() &&
                plate.is_valid();
            if (state.charge_buffered_.is_waiting() && may_charge) {
                state.charge_buffered_.forget();
                if (resources.pay(
                        ent, ability_def_of(ability_id::charge).slot, -tuning_.charge_gain,
                        tuning_.charge_cooldown_seconds
                    )) {
                    state.charging_       = true;
                    state.charge_elapsed_ = 0.0f;
                    state.charge_facing_  = ctx.heading.forward;
                    ++state.charge_count_;
                    world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("shield_charge");
                    world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("charge");
                }
            }
            if (state.charging_) {
                const float32 seconds = std::max(tuning_.charge_seconds, math::epsilon);
                orders.striking  = true;
                orders.busy      = true;
                orders.committed = true;
                orders.offer_drive(dash_drive(
                    state.charge_facing_, tuning_.charge_distance, seconds, state.charge_elapsed_, delta_time,
                    *ctx.drive, drive_rank::rush
                ));
                state.charge_elapsed_ += delta_time;
                state.charging_ = state.charge_elapsed_ < seconds;
            }
            if (plate.is_valid()) {
                strikes.swing(
                    plate, state.charging_, state.charge_count_,
                    {
                        .multiplier = tuning_.charge_multiplier,
                        .power      = strike_power::heavy,
                        .push       = tuning_.charge_push,
                        .manner     = strike_manner::blunt,
                    },
                    plate_box_name
                );
            }
            state.charge_buffered_.age(delta_time);

            orders.stance   = orders.stance || shield_up;
            state.guarding_ = combat.hold_guard(
                ent, shield_up && on_feet && !orders.held_by_other(system_name) && !body.is_body_locked()
            );
            orders.claim(system_name, state.charging_);
            world_->edit<ecs::animation_fsm_component>(ent).set_parameter("block", state.guarding_ ? 1.0f : 0.0f);
        }
    );
}

}  // namespace vw::game
