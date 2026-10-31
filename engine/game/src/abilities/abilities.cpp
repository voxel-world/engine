module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

static_assert(
    [] {
        for (std::size_t index = 0; index < ability_defs.size(); ++index) {
            if (std::to_underlying(ability_defs[index].id) != index) {
                return false;
            }
        }
        return true;
    }()
);

auto offer(
    ability_states& offered, ability_id id, float32 cost
) -> ability_state& {
    ability_state& one = offered[std::to_underlying(ability_def_of(id).slot)];
    one.held           = true;
    one.id             = id;
    one.cost           = cost;
    return one;
}

// см. docs/architecture/game-combat.md#игра-и-бой
auto abilities_of(
    const ecs::world& w, ecs::entity fighter
) -> ability_states {
    ability_states made{};
    for (const move_set& set : w.system<fighter_system>().move_sets()) {
        if (set.offer) {
            set.offer(fighter, made);
        }
    }
    if (const auto ability = w.system<class_ability_system>().ability_of(fighter)) {
        ability_state& one = offer(made, ability->id, ability->cost);
        if (const auto* effects = w.try_get<effects_component>(fighter)) {
            one.active_left = effects->get_seconds_left(ability->effect);
        }
    }

    const auto* waits = w.try_get<cooldown_component>(fighter);
    const auto* held  = w.try_get<resource_component>(fighter);
    for (std::size_t index = 0; index < made.size(); ++index) {
        ability_state& one = made[index];
        if (!one.held) {
            continue;
        }
        one.affordable = held == nullptr || one.cost <= 0.0f || held->value >= one.cost;
        if (waits != nullptr) {
            const auto slot  = static_cast<ability_slot>(index);
            one.seconds_left = waits->get_seconds_left(slot);
            one.seconds_full = waits->get_seconds_full(slot);
        }
    }
    return made;
}

}  // namespace vw::game
