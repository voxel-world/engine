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
    ecs::entity fighter
) -> void {
    if (!world_->has<shield_moves_component>(fighter)) {
        world_->modify(fighter).with<shield_moves_component>();
    }
}

auto shield_moves_system::revoke(
    ecs::entity fighter
) -> void {
    if (!world_->has<shield_moves_component>(fighter)) {
        return;
    }
    world_->modify(fighter).without<shield_moves_component>();
    world_->system<ecs::animation_fsm_system>().modify(fighter).set_parameter("block", 0.0f);
}

auto shield_moves_system::take_hit(
    ecs::entity fighter
) -> bool {
    auto* state = world_->try_get<shield_moves_component>(fighter);
    if (state == nullptr || !state->guarding_) {
        return false;
    }
    ++state->blocked_hits_;
    world_->system<ecs::animation_fsm_system>().modify(fighter).fire_trigger("block_impact");
    return true;
}

// см. docs/ENGINE.md#удар-по-персонажу-и-смерть
auto shield_moves_system::break_guard(
    ecs::entity fighter
) -> bool {
    auto* state = world_->try_get<shield_moves_component>(fighter);
    if (state == nullptr || !state->guarding_) {
        return false;
    }
    if (!world_->system<humanoid_reaction_system>().stagger(fighter)) {
        return false;
    }
    ++world_->get<shield_moves_component>(fighter).guard_breaks_;
    return true;
}

auto shield_moves_system::update(float32) -> void {
    auto& machines = world_->system<ecs::animation_fsm_system>();

    world_->for_each<shield_moves_component, humanoid_component, control_component>(
        [&](ecs::entity ent, shield_moves_component& state, humanoid_component& body,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            if (body.is_frozen()) {
                return;
            }

            const auto* dodge    = world_->try_get<dodge_component>(ent);
            const bool on_feet   = !(dodge != nullptr && dodge->is_mid_dodge()) && !body.has_leapt() &&
                !body.is_dead();
            const bool shield_up = input.get_frame().is_held(input_action::block);

            auto& orders    = body.orders();
            orders.stance   = orders.stance || shield_up;
            state.guarding_ = shield_up && on_feet && !orders.striking && !orders.winding &&
                !body.is_body_locked();
            machines.modify(ent).set_parameter("block", state.guarding_ ? 1.0f : 0.0f);
        }
    );
}

}  // namespace vw::game
