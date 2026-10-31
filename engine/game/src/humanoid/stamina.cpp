module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

stamina_system::stamina_system(
    ecs::world& w
)
    : world_{&w} {}

auto stamina_system::grant(
    ecs::entity fighter
) -> void {
    stamina_component stamina;
    stamina.stamina = tuning_.most();
    world_->modify(fighter).with<stamina_component>(std::move(stamina));
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto stamina_system::bar(
    ecs::entity fighter, bool barred
) -> void {
    if (auto* state = world_->registry().try_get<stamina_component>(fighter)) {
        state->barred = barred;
    }
}

auto stamina_system::can_pay(
    ecs::entity fighter, float32 amount
) const -> bool {
    const auto* state = world_->registry().try_get<stamina_component>(fighter);
    return state != nullptr && !state->barred && state->stamina >= amount;
}

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto stamina_system::pay(
    ecs::entity fighter, float32 amount
) -> bool {
    if (!can_pay(fighter, amount)) {
        return false;
    }
    auto& state      = world_->registry().get<stamina_component>(fighter);
    state.stamina  -= amount;
    state.rest_left = tuning_.regen_delay;
    return true;
}

auto stamina_system::drain(
    ecs::entity fighter, float32 amount
) -> bool {
    auto* state = world_->registry().try_get<stamina_component>(fighter);
    if (state == nullptr || state->barred || state->stamina <= 0.0f) {
        return false;
    }
    state->stamina   = std::max(state->stamina - amount, 0.0f);
    state->rest_left = tuning_.regen_delay;
    return true;
}

auto stamina_system::update(
    float32 delta_time
) -> void {
    const float32 most = tuning_.most();
    world_->registry().for_each<stamina_component>([&](ecs::entity ent, stamina_component& state) {
        if (world_->has<surface_placement_component>(ent)) {
            return;
        }
        if (const auto* body = world_->try_get<body_status_component>(ent); body != nullptr && body->frozen) {
            return;
        }
        if (state.rest_left > 0.0f) {
            state.rest_left = std::max(state.rest_left - delta_time, 0.0f);
        } else {
            state.stamina += tuning_.regen * delta_time;
        }
        state.stamina = std::clamp(state.stamina, 0.0f, most);
    });
}

}  // namespace vw::game
