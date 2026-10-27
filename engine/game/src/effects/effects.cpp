module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

auto stack_of(
    effect_kind kind
) -> effect_stack {
    switch (kind) {
        case effect_kind::stun:
            return effect_stack::diminish;
        case effect_kind::guard_broken:
        case effect_kind::parried:
            return effect_stack::strongest;
        case effect_kind::fury:
        case effect_kind::focus:
            break;
    }
    return effect_stack::refresh;
}

auto holds_still(
    effect_kind kind
) -> bool {
    return kind == effect_kind::stun || kind == effect_kind::guard_broken ||
        kind == effect_kind::parried;
}

auto effects_component::is_held_still() const -> bool {
    for (std::size_t index = 0; index < effect_kind_count; ++index) {
        if (left_[index] > 0.0f && holds_still(static_cast<effect_kind>(index))) {
            return true;
        }
    }
    return false;
}

auto effects_component::has_let_go() const -> bool {
    for (std::size_t index = 0; index < effect_kind_count; ++index) {
        if (ended_[index] && holds_still(static_cast<effect_kind>(index))) {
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

// см. docs/ENGINE.md#наложение-эффекта
auto effects_system::start(
    ecs::entity fighter, effect_kind kind, float32 seconds, effect_source source
) -> void {
    auto* held = world_->try_get<effects_component>(fighter);
    if (held == nullptr || seconds <= 0.0f) {
        return;
    }
    const auto index = std::to_underlying(kind);
    float32 given    = seconds;
    switch (stack_of(kind)) {
        case effect_stack::refresh:
            break;
        case effect_stack::add:
            given += held->left_[index];
            break;
        case effect_stack::diminish: {
            const auto last = static_cast<uint32>(rules_.stun_shares.size() - 1);
            given *= rules_.stun_shares[std::min(held->stun_tier_, last)];
            held->stun_tier_        = std::min(held->stun_tier_ + 1, last);
            held->stun_memory_left_ = rules_.stun_memory_seconds;
            [[fallthrough]];
        }
        case effect_stack::strongest:
            if (given <= held->left_[index]) {
                return;
            }
            break;
    }
    held->left_[index]   = given;
    held->full_[index]   = given;
    held->source_[index] = source;
}

auto effects_system::stop(
    ecs::entity fighter
) -> void {
    if (auto* held = world_->try_get<effects_component>(fighter)) {
        for (std::size_t index = 0; index < effect_kind_count; ++index) {
            held->ended_[index] = held->ended_[index] || held->left_[index] > 0.0f;
        }
        held->left_.fill(0.0f);
    }
}

auto effects_system::update(
    float32 delta_time
) -> void {
    world_->for_each<effects_component>([&](ecs::entity, effects_component& held) {
        held.ended_.fill(false);
        for (std::size_t index = 0; index < effect_kind_count; ++index) {
            float32& left = held.left_[index];
            if (left <= 0.0f) {
                continue;
            }
            left               = std::max(left - delta_time, 0.0f);
            held.ended_[index] = left <= 0.0f;
        }
        if (held.stun_tier_ > 0 && !held.is_active(effect_kind::stun)) {
            held.stun_memory_left_ -= delta_time;
            if (held.stun_memory_left_ <= 0.0f) {
                held.stun_tier_ = 0;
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
