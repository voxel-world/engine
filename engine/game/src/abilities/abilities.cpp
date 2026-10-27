module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

auto action_of(
    ability_slot slot
) -> input_action {
    switch (slot) {
        case ability_slot::first:
            return input_action::ability_1;
        case ability_slot::second:
            return input_action::ability_2;
        case ability_slot::third:
            return input_action::ability_3;
        case ability_slot::class_ability:
            return input_action::ability_class;
    }
    return input_action::ability_class;
}

// см. docs/ENGINE.md#способности-бойца
auto abilities_of(
    const ecs::world& w, ecs::entity fighter
) -> ability_states {
    ability_states made{};
    const auto* waits = w.try_get<cooldown_component>(fighter);
    const auto* held  = w.try_get<resource_component>(fighter);
    const auto hold   = [&](ability_slot slot, std::string_view name, float32 cost)
        -> ability_state& {
        ability_state& one = made[std::to_underlying(slot)];
        one.held           = true;
        one.name           = name;
        one.cost           = cost;
        one.affordable     = held == nullptr || cost <= 0.0f || held->get_value() >= cost;
        if (waits != nullptr) {
            one.seconds_left = waits->get_seconds_left(slot);
            one.seconds_full = waits->get_seconds_full(slot);
        }
        return one;
    };

    const auto* kit = w.try_get<fighter_component>(fighter);
    if (kit != nullptr && kit->get_loadout() == loadout::melee) {
        const auto* sword          = w.try_get<sword_moves_component>(fighter);
        const move_table moves     = sword != nullptr ? sword->get_moves() : move_table{};
        const sword_tuning& tuning = w.system<sword_moves_system>().tuning();
        if (moves.whirls) {
            hold(ability_slot::first, "whirl", tuning.whirl_cost);
        }
        if (moves.pommels) {
            hold(ability_slot::second, "pommel", tuning.pommel_cost);
        }
        const auto* hands  = w.try_get<equipment_component>(fighter);
        const auto* shield = w.try_get<shield_moves_component>(fighter);
        if (hands != nullptr && hands->get_item_entity(hand_side::left).is_valid() &&
            (shield == nullptr || shield->get_moves().shield_charges)) {
            const float32 gain = w.system<shield_moves_system>().tuning().charge_gain;
            hold(ability_slot::third, "charge", -gain);
        }
    } else if (kit != nullptr && kit->get_loadout() == loadout::bow) {
        const auto* bow = w.try_get<bow_moves_component>(fighter);
        if (bow == nullptr || bow->get_moves().bow_abilities) {
            const bow_tuning& tuning = w.system<bow_moves_system>().tuning();
            const auto* outfit       = w.try_system<outfit_system>();
            const auto arrows = outfit != nullptr ? outfit->catalog().arrow_kind() : std::nullopt;
            const bool quiver = arrows && w.has<inventory_component>(fighter);
            const bool stocked = !quiver || outfit->count_of(fighter, *arrows) > 0;
            hold(ability_slot::first, "volley", tuning.volley_cost).stocked = stocked;
            hold(ability_slot::second, "pin", tuning.pin_cost).stocked      = stocked;
            hold(ability_slot::third, "backstep", tuning.backstep_cost);
        }
    }

    if (const auto ability = w.system<class_ability_system>().ability_of(fighter)) {
        auto& one = hold(
            ability_slot::class_ability, ability->effect == effect_kind::fury ? "fury" : "focus",
            ability->cost
        );
        if (const auto* effects = w.try_get<effects_component>(fighter)) {
            one.active_left = effects->get_seconds_left(ability->effect);
        }
    }
    return made;
}

}  // namespace vw::game
