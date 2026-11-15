module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {

resource_system::resource_system(
    ecs::world& w
)
    : world_{&w} {}

auto resource_system::grant(
    ecs::entity fighter, resource_kind kind
) -> void {
    revoke(fighter);
    if (kind == resource_kind::none) {
        return;
    }
    resource_component held;
    held.kind  = kind;
    held.max   = kind == resource_kind::rage ? rules_.rage_max : rules_.energy_max;
    held.value = kind == resource_kind::energy ? held.max : 0.0f;
    world_->modify(fighter).with(std::move(held)).with<cooldown_component>();
}

auto resource_system::revoke(
    ecs::entity fighter
) -> void {
    if (world_->has<resource_component>(fighter)) {
        world_->modify(fighter).without<resource_component>();
    }
    if (world_->has<cooldown_component>(fighter)) {
        world_->modify(fighter).without<cooldown_component>();
    }
}

auto resource_system::give(
    ecs::entity fighter, float32 amount
) -> void {
    if (auto* held = world_->registry().try_get<resource_component>(fighter)) {
        held->value = math::clamp(held->value + amount, 0.0f, held->max);
    }
}

auto resource_system::gain_(
    ecs::entity fighter, resource_kind kind, float32 amount
) -> void {
    auto* held = world_->registry().try_get<resource_component>(fighter);
    if (held != nullptr && held->kind == kind) {
        held->value = math::clamp(held->value + amount, 0.0f, held->max);
    }
}

auto resource_system::can_pay(
    ecs::entity fighter, ability_slot slot, float32 cost
) const -> bool {
    const auto* waits = world_->registry().try_get<cooldown_component>(fighter);
    const auto* held  = world_->try_get<resource_component>(fighter);
    if (waits != nullptr && !waits->is_ready(slot)) {
        return false;
    }
    return held == nullptr || cost <= 0.0f || held->value >= cost;
}

auto resource_system::pay(
    ecs::entity fighter, ability_slot slot, float32 cost, float32 cooldown_seconds
) -> bool {
    if (!can_pay(fighter, slot, cost)) {
        return false;
    }
    if (auto* held = world_->registry().try_get<resource_component>(fighter)) {
        held->value = math::clamp(held->value - cost, 0.0f, held->max);
    }
    if (auto* waits = world_->registry().try_get<cooldown_component>(fighter)) {
        waits->left[std::to_underlying(slot)] = std::max(cooldown_seconds, 0.0f);
        waits->full[std::to_underlying(slot)] = std::max(cooldown_seconds, 0.0f);
    }
    return true;
}

auto resource_system::update(
    float32 delta_time
) -> void {
    for (const auto& outcome : world_->tick_events<blow_outcome>(blow_cursor_)) {
        const bool landed =
            outcome.result != blow_result::ignored && outcome.result != blow_result::parried;
        const bool held_off =
            outcome.result == blow_result::blocked || outcome.result == blow_result::parried;

        for (const ecs::entity side : {outcome.attacker, outcome.target}) {
            if (auto* held = world_->registry().try_get<resource_component>(side)) {
                held->quiet_seconds = 0.0f;
            }
        }

        if (landed && !outcome.ranged) {
            gain_(outcome.attacker, resource_kind::rage, rules_.rage_per_hit);
        }
        if (held_off) {
            gain_(
                outcome.target,
                resource_kind::rage,
                outcome.result == blow_result::parried ?
                    rules_.rage_per_parry :
                    rules_.rage_per_block
            );
        }
        if (outcome.damage > 0) {
            gain_(outcome.target, resource_kind::rage, rules_.rage_per_wound);
            auto* held = world_->registry().try_get<resource_component>(outcome.target);
            if (held != nullptr && held->kind == resource_kind::energy) {
                held->stall_left = rules_.energy_stall_seconds;
            }
        }
        if (outcome.ranged && outcome.damage > 0) {
            const auto* own   = world_->try_get<ecs::transform_component>(outcome.attacker);
            const auto* their = world_->try_get<ecs::transform_component>(outcome.target);
            const bool far    = own != nullptr && their != nullptr &&
                math::length(their->get_position() - own->get_position()) >=
                    rules_.energy_far_distance;
            const bool strong =
                std::to_underlying(outcome.power) >= std::to_underlying(strike_power::heavy);
            gain_(
                outcome.attacker,
                resource_kind::energy,
                far || strong ? rules_.energy_per_far_arrow : rules_.energy_per_arrow
            );
        }
    }

    world_->registry().for_each<resource_component>([&](ecs::entity, resource_component& held) {
        if (held.kind == resource_kind::rage) {
            held.quiet_seconds += delta_time;
            if (held.quiet_seconds >= rules_.rage_idle_seconds) {
                held.value = std::max(held.value - rules_.rage_leak_per_second * delta_time, 0.0f);
            }
        } else if (held.kind == resource_kind::energy) {
            if (held.stall_left > 0.0f) {
                held.stall_left = std::max(held.stall_left - delta_time, 0.0f);
            } else {
                held.value = std::min(held.value + rules_.energy_per_second * delta_time, held.max);
            }
        }
    });

    world_->registry().for_each<cooldown_component>([&](ecs::entity, cooldown_component& waits) {
        for (float32& left : waits.left) {
            left = std::max(left - delta_time, 0.0f);
        }
    });
}

}  // namespace vw::game
