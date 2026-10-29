module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

class_ability_system::class_ability_system(
    ecs::world& w
)
    : world_(&w) {}

auto class_ability_system::ability_of(
    ecs::entity fighter
) const -> std::optional<class_ability> {
    const auto* own = world_->try_get<class_component>(fighter);
    if (own == nullptr || !world_->has<effects_component>(fighter)) {
        return std::nullopt;
    }
    return world_->system<fighter_system>().classes().get(own->get_kind()).ability;
}

// см. docs/ENGINE.md#временные-эффекты
auto class_ability_system::use_class_ability(
    ecs::entity fighter
) -> bool {
    const auto ability = ability_of(fighter);
    if (!ability) {
        return false;
    }
    auto& effects     = world_->system<effects_system>();
    const auto* vigor = world_->try_get<health_component>(fighter);
    if ((vigor != nullptr && vigor->is_spent()) || effects.is_active(fighter, ability->effect)) {
        return false;
    }
    if (!world_->system<resource_system>().pay(fighter, ability_def_of(ability->id).slot, ability->cost, 0.0f)) {
        return false;
    }
    effects.start(fighter, ability->effect, ability->seconds, effect_source::ability);
    return true;
}

auto class_ability_system::update(
    float32
) -> void {
    auto& effects   = world_->system<effects_system>();
    auto& resources = world_->system<resource_system>();
    world_->for_each<ecs::edit<effects_component>>([&](ecs::entity ent, effects_component& held) {
        const auto* vigor = world_->try_get<health_component>(ent);
        if (vigor != nullptr && vigor->is_spent()) {
            effects.stop(ent);
        }
        const auto ability = ability_of(ent);
        if (ability && held.has_ended(ability->effect)) {
            static_cast<void>(resources.pay(
                ent, ability_def_of(ability->id).slot, 0.0f, ability->cooldown_seconds
            ));
        }
    });

    world_->for_each<ecs::edit<effects_component>, control_component>(
        [&](ecs::entity ent, effects_component&, const control_component& input) {
            const auto ability = ability_of(ent);
            if (ability && input.get_frame().was_pressed(ability_def_of(ability->id).action()) &&
                !world_->has<surface_placement_component>(ent)) {
                static_cast<void>(use_class_ability(ent));
            }
        }
    );
}

auto class_ability_system::damage_multiplier(
    ecs::entity attacker
) const -> float32 {
    return world_->system<effects_system>().is_active(attacker, effect_kind::fury)
        ? rules_.fury_damage_multiplier
        : 1.0f;
}

auto class_ability_system::steadiness_of(
    ecs::entity target, poise own
) const -> poise {
    if (!world_->system<effects_system>().is_active(target, effect_kind::fury) ||
        own == poise::unbreakable) {
        return own;
    }
    return static_cast<poise>(std::to_underlying(own) + 1);
}

}  // namespace vw::game
