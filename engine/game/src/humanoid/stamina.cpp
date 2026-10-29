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
    stamina.stamina_ = tuning_.most();
    world_->modify(fighter).with<stamina_component>(std::move(stamina));
}

// см. docs/ENGINE.md#числа-из-вещей
auto stamina_system::bar(
    ecs::entity fighter, bool barred
) -> void {
    if (auto* state = world_->try_edit<stamina_component>(fighter)) {
        state->barred_ = barred;
    }
}

auto stamina_system::can_pay(
    ecs::entity fighter, float32 amount
) const -> bool {
    const auto* state = world_->try_edit<stamina_component>(fighter);
    return state != nullptr && !state->barred_ && state->stamina_ >= amount;
}

// см. docs/ENGINE.md#выносливость
auto stamina_system::pay(
    ecs::entity fighter, float32 amount
) -> bool {
    if (!can_pay(fighter, amount)) {
        return false;
    }
    auto& state      = world_->edit<stamina_component>(fighter);
    state.stamina_  -= amount;
    state.rest_left_ = tuning_.regen_delay;
    return true;
}

auto stamina_system::drain(
    ecs::entity fighter, float32 amount
) -> bool {
    auto* state = world_->try_edit<stamina_component>(fighter);
    if (state == nullptr || state->barred_ || state->stamina_ <= 0.0f) {
        return false;
    }
    state->stamina_   = std::max(state->stamina_ - amount, 0.0f);
    state->rest_left_ = tuning_.regen_delay;
    return true;
}

auto stamina_system::update(
    float32 delta_time
) -> void {
    const float32 most = tuning_.most();
    world_->for_each<ecs::edit<stamina_component>>([&](ecs::entity ent, stamina_component& state) {
        if (world_->has<surface_placement_component>(ent)) {
            return;
        }
        if (const auto* body = world_->try_get<body_status_component>(ent); body != nullptr && body->is_frozen()) {
            return;
        }
        if (state.rest_left_ > 0.0f) {
            state.rest_left_ = std::max(state.rest_left_ - delta_time, 0.0f);
        } else {
            state.stamina_ += tuning_.regen * delta_time;
        }
        state.stamina_ = std::clamp(state.stamina_, 0.0f, most);
    });
}

}  // namespace vw::game
