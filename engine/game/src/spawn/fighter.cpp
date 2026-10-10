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
    if (!world_->has<control_component>(fighter)) {
        world_->modify(fighter).with<control_component>();
    }
    if (recipe.dodges) {
        world_->system<dodge_system>().grant(fighter);
    }
    if (recipe.arms != loadout::unarmed) {
        arm(fighter, recipe.arms);
    }
    return fighter;
}

auto fighter_system::give(
    ecs::entity fighter, item_kind item
) -> void {
    if (!world_->system<equipment_system>().hold(fighter, item)) {
        return;
    }
    switch (item) {
        case item_kind::sword:
            world_->system<sword_moves_system>().grant(fighter);
            break;
        case item_kind::shield:
            world_->system<shield_moves_system>().grant(fighter);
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
    world_->system<bow_moves_system>().revoke(fighter);
    world_->system<equipment_system>().put_away(fighter);

    if (wanted == loadout::melee) {
        give(fighter, item_kind::sword);
        give(fighter, item_kind::shield);
    } else if (wanted == loadout::bow) {
        give(fighter, item_kind::bow);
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
