module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

effects_system::effects_system(
    ecs::world& w
)
    : world_(&w) {}

auto effects_system::grant(
    ecs::entity fighter
) -> void {
    if (!world_->has<effects_component>(fighter)) {
        world_->modify(fighter).with<effects_component>();
    }
}

auto effects_system::start(
    ecs::entity fighter, effect_kind kind, float32 seconds
) -> void {
    if (auto* held = world_->try_get<effects_component>(fighter)) {
        held->left_[std::to_underlying(kind)] = std::max(seconds, 0.0f);
        held->full_[std::to_underlying(kind)] = std::max(seconds, 0.0f);
    }
}

auto effects_system::stop(
    ecs::entity fighter
) -> void {
    if (auto* held = world_->try_get<effects_component>(fighter)) {
        held->left_.fill(0.0f);
    }
}

auto effects_system::ability_of(
    ecs::entity fighter
) const -> std::optional<class_ability> {
    const auto* own = world_->try_get<class_component>(fighter);
    if (own == nullptr || !world_->has<effects_component>(fighter)) {
        return std::nullopt;
    }
    switch (own->get_kind()) {
        case class_kind::warrior:
            return class_ability{
                .effect           = effect_kind::fury,
                .cost             = rules_.fury_cost,
                .seconds          = rules_.fury_seconds,
                .cooldown_seconds = rules_.fury_cooldown_seconds,
            };
        case class_kind::archer:
            return class_ability{
                .effect           = effect_kind::focus,
                .cost             = rules_.focus_cost,
                .seconds          = rules_.focus_seconds,
                .cooldown_seconds = rules_.focus_cooldown_seconds,
            };
        case class_kind::none:
            break;
    }
    return std::nullopt;
}

// см. docs/ENGINE.md#временные-эффекты
auto effects_system::use_class_ability(
    ecs::entity fighter
) -> bool {
    const auto ability = ability_of(fighter);
    if (!ability) {
        return false;
    }
    const auto* vigor = world_->try_get<health_component>(fighter);
    if ((vigor != nullptr && vigor->is_spent()) || is_active(fighter, ability->effect)) {
        return false;
    }
    if (!world_->system<resource_system>().pay(fighter, ability_slot::class_ability, ability->cost, 0.0f)) {
        return false;
    }
    start(fighter, ability->effect, ability->seconds);
    return true;
}

auto effects_system::cooldown_of(
    effect_kind kind
) const -> float32 {
    return kind == effect_kind::fury ? rules_.fury_cooldown_seconds : rules_.focus_cooldown_seconds;
}

auto effects_system::update(
    float32 delta_time
) -> void {
    auto& resources = world_->system<resource_system>();
    world_->for_each<effects_component>([&](ecs::entity ent, effects_component& held) {
        const auto* vigor = world_->try_get<health_component>(ent);
        const bool spent  = vigor != nullptr && vigor->is_spent();
        for (std::size_t index = 0; index < effect_kind_count; ++index) {
            float32& left = held.left_[index];
            if (left <= 0.0f) {
                continue;
            }
            left = spent ? 0.0f : std::max(left - delta_time, 0.0f);
            if (left <= 0.0f) {
                static_cast<void>(resources.pay(
                    ent, ability_slot::class_ability, 0.0f, cooldown_of(static_cast<effect_kind>(index))
                ));
            }
        }
    });

    world_->for_each<effects_component, control_component>(
        [&](ecs::entity ent, effects_component&, const control_component& input) {
            if (input.get_frame().was_pressed(input_action::ability_class) &&
                !world_->has<surface_placement_component>(ent)) {
                static_cast<void>(use_class_ability(ent));
            }
        }
    );
}

auto effects_system::is_active(
    ecs::entity fighter, effect_kind kind
) const -> bool {
    const auto* held = world_->try_get<effects_component>(fighter);
    return held != nullptr && held->is_active(kind);
}

auto effects_system::damage_multiplier(
    ecs::entity attacker
) const -> float32 {
    return is_active(attacker, effect_kind::fury) ? rules_.fury_damage_multiplier : 1.0f;
}

auto effects_system::steadiness_of(
    ecs::entity target, poise own
) const -> poise {
    if (!is_active(target, effect_kind::fury) || own == poise::unbreakable) {
        return own;
    }
    return static_cast<poise>(std::to_underlying(own) + 1);
}

}  // namespace vw::game
