module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

static_assert(
    [] {
        for (std::size_t index = 0; index < effect_defs.size(); ++index) {
            if (std::to_underlying(effect_defs[index].kind) != index) {
                return false;
            }
        }
        return true;
    }()
);

auto effects_component::is_held_still() const -> bool {
    for (std::size_t index = 0; index < effect_kind_count; ++index) {
        if (left[index] > 0.0f && effect_defs[index].holds_still) {
            return true;
        }
    }
    return false;
}

auto effects_component::has_let_go() const -> bool {
    for (std::size_t index = 0; index < effect_kind_count; ++index) {
        if (ended[index] && effect_defs[index].holds_still) {
            return true;
        }
    }
    return false;
}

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

// см. docs/architecture/game-combat.md#игра-и-бой
auto effects_system::start(
    ecs::entity fighter, effect_kind kind, float32 seconds, effect_source source
) -> void {
    auto* held = world_->registry().try_get<effects_component>(fighter);
    if (held == nullptr || seconds <= 0.0f) {
        return;
    }
    const auto index = std::to_underlying(kind);
    float32 given    = seconds;
    switch (effect_def_of(kind).stack) {
        case effect_stack::refresh:
            break;
        case effect_stack::diminish: {
            const auto last = static_cast<uint32>(rules_.stun_shares.size() - 1);
            given *= rules_.stun_shares[std::min(held->stun_tier, last)];
            held->stun_tier        = std::min(held->stun_tier + 1, last);
            held->stun_memory_left = rules_.stun_memory_seconds;
            [[fallthrough]];
        }
        case effect_stack::strongest:
            if (given <= held->left[index]) {
                return;
            }
            break;
    }
    held->left[index]   = given;
    held->full[index]   = given;
    held->source[index] = source;
}

auto effects_system::stop(
    ecs::entity fighter
) -> void {
    if (auto* held = world_->registry().try_get<effects_component>(fighter)) {
        for (std::size_t index = 0; index < effect_kind_count; ++index) {
            held->ended[index] = held->ended[index] || held->left[index] > 0.0f;
        }
        held->left.fill(0.0f);
    }
}

auto effects_system::update(
    float32 delta_time
) -> void {
    world_->registry().for_each<effects_component>([&](ecs::entity, effects_component& held) {
        held.ended.fill(false);
        for (std::size_t index = 0; index < effect_kind_count; ++index) {
            float32& left = held.left[index];
            if (left <= 0.0f) {
                continue;
            }
            left               = std::max(left - delta_time, 0.0f);
            held.ended[index] = left <= 0.0f;
        }
        if (held.stun_tier > 0 && !held.is_active(effect_kind::stun)) {
            held.stun_memory_left -= delta_time;
            if (held.stun_memory_left <= 0.0f) {
                held.stun_tier = 0;
            }
        }
    });
}

auto effects_system::is_active(
    ecs::entity fighter, effect_kind kind
) const -> bool {
    const auto* held = world_->try_get<effects_component>(fighter);
    return held != nullptr && held->is_active(kind);
}

auto effects_system::is_held_still(
    ecs::entity fighter
) const -> bool {
    const auto* held = world_->try_get<effects_component>(fighter);
    return held != nullptr && held->is_held_still();
}

}  // namespace vw::game
