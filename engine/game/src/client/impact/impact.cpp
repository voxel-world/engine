module vw.game.client;

import std;
import vw.core;
import vw.world;

namespace vw::client {

presentation_impact_system::presentation_impact_system(
    ecs::world& w
)
    : world_{&w} {}

auto presentation_impact_system::shake_of(
    ecs::entity fighter
) const -> float32 {
    const auto* felt = world_->try_get<presentation_impact_component>(fighter);
    return felt != nullptr ? felt->shake * tuning_.shake_distance : 0.0f;
}

auto presentation_impact_system::felt_by_(
    ecs::entity fighter
) -> presentation_impact_component* {
    if (!world_->has<humanoid_rig_component>(fighter)) {
        return nullptr;
    }
    if (!world_->has<presentation_impact_component>(fighter)) {
        world_->modify(fighter).with<presentation_impact_component>();
    }
    return world_->registry().try_get<presentation_impact_component>(fighter);
}

auto presentation_impact_system::show_(
    const shown_flash& flash
) const -> void {
    auto& models     = world_->system<ecs::model_system>();
    const auto paint = [&](ecs::entity part) {
        if (part.is_valid() && world_->has<ecs::model_component>(part)) {
            models.flash(part, flash.color, flash.strength);
        }
    };

    if (const auto* body = world_->try_get<humanoid_rig_component>(flash.fighter)) {
        for (const ecs::entity part : body->get_parts()) {
            paint(part);
        }
    }
}

auto presentation_impact_system::update(
    float32 delta_time
) -> void {
    for (const auto& warning : world_->tick_events<game::sword_warning>(warning_cursor_)) {
        if (warning.blade.is_valid()) {
            world_->system<ecs::model_system>().flash(
                warning.blade, tuning_.warning_color, warning.lit ? 1.0F : 0.0F
            );
        }
    }

    for (const auto& outcome : world_->tick_events<blow_outcome>(blow_cursor_)) {
        const bool heavy =
            std::to_underlying(outcome.power) >= std::to_underlying(strike_power::heavy);
        const bool jolts = heavy || outcome.crit || outcome.result == blow_result::parried ||
            outcome.result == blow_result::guard_broken;

        if (auto* felt = felt_by_(outcome.target)) {
            if (outcome.damage > 0) {
                felt->flash_seconds = tuning_.flash_seconds;
                felt->flash_left    = tuning_.flash_seconds;
                felt->flash_color   = tuning_.flash_color;
                felt->flashing      = true;
            }

            if (jolts) {
                felt->shake = 1.0f;
            }
        }
        if (jolts) {
            if (auto* dealt = felt_by_(outcome.attacker)) {
                dealt->shake = 1.0f;
            }
        }
    }

    flashes_.clear();
    world_->registry().for_each<presentation_impact_component, body_status_component>(
        [&](
            ecs::entity ent, presentation_impact_component& felt, const body_status_component& body
        ) {
            if (felt.flashing) {
                flashes_.push_back({ent, felt.flash_color, felt.get_flash_strength()});
                felt.flashing = felt.flash_left > 0.0f;
                felt.flash_left -= delta_time;
            }

            if (felt.shake > 0.0f) {
                felt.shake = tuning_.shake_seconds > 0.0f ?
                    std::max(felt.shake - delta_time / tuning_.shake_seconds, 0.0f) :
                    0.0f;
            }
        }
    );

    for (const auto& flash : flashes_) {
        show_(flash);
    }
}

}  // namespace vw::client
