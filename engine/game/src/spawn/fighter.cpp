module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

auto fighter_tuning::body() const -> humanoid_tuning& {
    return world_->system<humanoid_system>().tuning();
}

auto fighter_tuning::dodge() const -> dodge_tuning& {
    return world_->system<dodge_system>().tuning();
}

auto fighter_tuning::sword() const -> sword_tuning& {
    return world_->system<sword_moves_system>().tuning();
}

auto fighter_tuning::bow() const -> bow_tuning& {
    return world_->system<bow_moves_system>().tuning();
}

fighter_system::fighter_system(
    ecs::world& w
)
    : world_{&w} {}

auto fighter_system::spawn(
    const fighter_recipe& recipe
) -> ecs::entity {
    const auto fighter = world_->system<humanoid_system>().spawn(recipe.body);
    world_->modify(fighter).with<equipment_component>().with<fighter_component>();
    const auto parts = world_->get<humanoid_component>(fighter).get_parts();
    const std::array<body_zone, 6> zones{
        body_zone::torso, body_zone::head, body_zone::limb,
        body_zone::limb,  body_zone::limb, body_zone::limb,
    };
    for (std::size_t index = 0; index < parts.size(); ++index) {
        if (parts[index].is_valid()) {
            world_->modify(parts[index]).with(hurtbox_component{fighter, zones[index]});
        }
    }
    if (!world_->has<control_component>(fighter)) {
        world_->modify(fighter).with<control_component>();
    }
    world_->system<combat_system>().enlist(fighter, recipe.side, recipe.health, recipe.stats);
    {
        auto& made         = world_->get<fighter_component>(fighter);
        made.shield_block_ = recipe.shield_block;
        made.shield_guard_ = recipe.shield_guard;
    }
    if (recipe.dodges) {
        world_->system<dodge_system>().grant(fighter);
    }
    arm(fighter, recipe.arms);
    return fighter;
}

auto fighter_system::give(
    ecs::entity fighter, item_kind item
) -> void {
    if (!world_->system<equipment_system>().hold(fighter, item)) {
        return;
    }
    const auto& hands = world_->get<equipment_component>(fighter);
    switch (item) {
        case item_kind::sword:
            world_->system<sword_moves_system>().grant(fighter);
            world_->system<strike_system>().fit(hands.get_item_entity(hand_side::right), fighter);
            break;
        case item_kind::shield:
            world_->system<shield_moves_system>().grant(fighter);
            if (const auto* made = world_->try_get<fighter_component>(fighter)) {
                world_->system<combat_system>().shield(
                    fighter, made->shield_block_, made->shield_guard_
                );
            }
            world_->modify(hands.get_item_entity(hand_side::left))
                .with(hurtbox_component{fighter, body_zone::shield, hurtbox_shape::authored});
            break;
        case item_kind::bow:
            world_->system<bow_moves_system>().grant(fighter);
            break;
        case item_kind::none:
            break;
    }
}

auto fighter_system::arm(
    ecs::entity fighter, loadout wanted
) -> void {
    if (!world_->has<humanoid_component>(fighter) || !world_->has<fighter_component>(fighter)) {
        return;
    }

    world_->system<sword_moves_system>().revoke(fighter);
    world_->system<shield_moves_system>().revoke(fighter);
    world_->system<combat_system>().unshield(fighter);
    world_->system<bow_moves_system>().revoke(fighter);
    world_->system<unarmed_moves_system>().revoke(fighter);
    world_->system<equipment_system>().put_away(fighter);

    if (wanted == loadout::melee) {
        give(fighter, item_kind::sword);
        give(fighter, item_kind::shield);
    } else if (wanted == loadout::bow) {
        give(fighter, item_kind::bow);
    } else {
        world_->system<unarmed_moves_system>().grant(fighter);
    }

    world_->get<fighter_component>(fighter).loadout_ = wanted;
}

auto fighter_system::update(float32) -> void {
    arming_.clear();

    world_->for_each<fighter_component, control_component>(
        [&](ecs::entity ent, const fighter_component& state, const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            const auto& frame = input.get_frame();
            if (frame.was_pressed(input_action::loadout_melee)) {
                arming_.push_back(
                    {ent, state.loadout_ == loadout::melee ? loadout::unarmed : loadout::melee}
                );
            }
            if (frame.was_pressed(input_action::loadout_bow)) {
                arming_.push_back(
                    {ent, state.loadout_ == loadout::bow ? loadout::unarmed : loadout::bow}
                );
            }
        }
    );

    for (const auto& pending : arming_) {
        arm(pending.fighter, pending.wanted);
    }
}

}  // namespace vw::game
