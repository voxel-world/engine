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
        made.moves_        = recipe.moves;
        made.parries_      = recipe.parries;
        made.innards_      = recipe.innards;
        made.kind_         = std::string{recipe.kind};
        made.rank_         = recipe.rank;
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
    const auto* made      = world_->try_get<fighter_component>(fighter);
    const move_table moves = made != nullptr ? made->moves_ : move_table{};
    const auto& hands = world_->get<equipment_component>(fighter);
    switch (item) {
        case item_kind::sword:
            world_->system<sword_moves_system>().grant(fighter, moves);
            world_->system<strike_system>().fit(hands.get_item_entity(hand_side::right), fighter);
            break;
        case item_kind::shield:
            world_->system<shield_moves_system>().grant(fighter, moves);
            if (const auto* armed = world_->try_get<fighter_component>(fighter)) {
                world_->system<combat_system>().shield(
                    fighter, armed->shield_block_, armed->shield_guard_, armed->parries_
                );
            }
            world_->modify(hands.get_item_entity(hand_side::left))
                .with(hurtbox_component{fighter, body_zone::shield, hurtbox_shape::authored});
            world_->system<strike_system>().fit(hands.get_item_entity(hand_side::left), fighter);
            break;
        case item_kind::bow:
            world_->system<bow_moves_system>().grant(fighter, moves);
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

// см. docs/ENGINE.md#числа-из-вещей
auto fighter_system::hold(
    ecs::entity fighter, const held_kit& kit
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

    give(fighter, kit.weapon);
    give(fighter, kit.offhand);
    if (kit.offhand == item_kind::shield && kit.block_durability > 0.0f) {
        world_->system<combat_system>().shield(
            fighter, kit.block_threshold, kit.block_durability,
            world_->get<fighter_component>(fighter).parries_
        );
    }
    if (kit.weapon == item_kind::none) {
        world_->system<unarmed_moves_system>().grant(fighter);
    }

    loadout held = loadout::unarmed;
    if (kit.weapon == item_kind::sword) {
        held = loadout::melee;
    } else if (kit.weapon == item_kind::bow) {
        held = loadout::bow;
    }
    world_->get<fighter_component>(fighter).loadout_ = held;
}

// см. docs/ENGINE.md#класс
auto fighter_system::become(
    ecs::entity fighter, class_kind wanted
) -> void {
    if (!world_->has<fighter_component>(fighter) || wanted == class_kind::none) {
        return;
    }
    const class_spec& spec = wanted == class_kind::warrior ? classes_.warrior : classes_.archer;

    class_component chosen;
    chosen.kind_ = wanted;
    world_->modify(fighter).with(std::move(chosen));

    if (auto* stats = world_->try_get<combat_stats_component>(fighter)) {
        stats->armor      = spec.armor;
        stats->steadiness = spec.steadiness;
    }
    world_->system<combat_system>().resize(fighter, spec.health);
    world_->system<dodge_system>().grant(fighter, spec.dodge);
    world_->system<resource_system>().grant(fighter, spec.resource);
    world_->system<effects_system>().grant(fighter);
    world_->system<effects_system>().stop(fighter);
    if (world_->has<outfit_component>(fighter)) {
        world_->system<outfit_system>().start_as(fighter, wanted);
    } else {
        arm(fighter, spec.arms);
    }
}

auto fighter_system::update(float32) -> void {
    arming_.clear();

    world_->for_each<fighter_component, control_component>(
        [&](ecs::entity ent, const fighter_component& state, const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            const auto& frame = input.get_frame();
            const auto* own   = world_->try_get<class_component>(ent);
            const auto current = own != nullptr ? own->get_kind() : class_kind::none;
            const auto asked   = [&](input_action key, loadout arms, class_kind cls) {
                if (!frame.was_pressed(key)) {
                    return;
                }
                if (keys_pick_class_ && current != cls) {
                    arming_.push_back({ent, arms, cls});
                } else if (!world_->has<outfit_component>(ent)) {
                    arming_.push_back({ent, state.loadout_ == arms ? loadout::unarmed : arms});
                }
            };
            asked(input_action::loadout_melee, loadout::melee, class_kind::warrior);
            asked(input_action::loadout_bow, loadout::bow, class_kind::archer);
        }
    );

    for (const auto& pending : arming_) {
        if (pending.cls != class_kind::none) {
            become(pending.fighter, pending.cls);
        } else {
            arm(pending.fighter, pending.wanted);
        }
    }
}

}  // namespace vw::game
