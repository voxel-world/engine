module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

impact_system::impact_system(
    ecs::world& w
)
    : world_{&w} {}

auto impact_system::shake_of(
    ecs::entity fighter
) const -> float32 {
    const auto* felt = world_->try_get<impact_component>(fighter);
    return felt != nullptr ? felt->shake_ * tuning_.shake_distance : 0.0f;
}

auto impact_system::felt_by_(
    ecs::entity fighter
) -> impact_component* {
    if (!world_->has<humanoid_rig_component>(fighter)) {
        return nullptr;
    }
    if (!world_->has<impact_component>(fighter)) {
        world_->modify(fighter).with<impact_component>();
    }
    return world_->try_edit<impact_component>(fighter);
}

auto impact_system::show_(
    const shown_flash& flash
) const -> void {
    auto& models = world_->system<ecs::model_system>();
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

auto impact_system::update(
    float32 delta_time
) -> void {
    auto& reactions = world_->system<humanoid_reaction_system>();

    for (const auto& outcome : world_->tick_events<blow_outcome>(blow_cursor_)) {
        const bool heavy = std::to_underlying(outcome.power) >= std::to_underlying(strike_power::heavy);
        const float32 stop = (heavy ? tuning_.heavy_stop_seconds : tuning_.light_stop_seconds) *
            (outcome.crit ? tuning_.crit_stop_scale : 1.0f);

        reactions.freeze(outcome.target, stop);
        if (!outcome.ranged) {
            reactions.freeze(outcome.attacker, stop);
        }

        const bool turned_away = outcome.result == blow_result::blocked ||
            outcome.result == blow_result::parried || outcome.result == blow_result::guard_broken;
        const bool jolts = heavy || outcome.crit || outcome.result == blow_result::parried ||
            outcome.result == blow_result::guard_broken;

        if (auto* felt = felt_by_(outcome.target)) {
            if (outcome.damage > 0) {
                felt->flash_seconds_ = tuning_.flash_seconds;
                felt->flash_left_    = tuning_.flash_seconds;
                felt->flash_color_   = tuning_.flash_color;
                felt->flashing_      = true;
            }

            const auto* own   = world_->try_get<ecs::transform_component>(outcome.attacker);
            const auto* their = world_->try_get<ecs::transform_component>(outcome.target);
            if (outcome.push > 0.0f && !turned_away && own != nullptr && their != nullptr) {
                vec3f away = their->get_position() - own->get_position();
                away.y     = 0.0f;
                if (math::length(away) > math::epsilon) {
                    felt->pending_push_ = math::normalize(away) * outcome.push;
                }
            }
            if (jolts) {
                felt->shake_ = 1.0f;
            }
        }
        if (jolts) {
            if (auto* dealt = felt_by_(outcome.attacker)) {
                dealt->shake_ = 1.0f;
            }
        }
    }

    flashes_.clear();
    pushes_.clear();
    world_->for_each<ecs::edit<impact_component>, body_status_component>(
        [&](ecs::entity ent, impact_component& felt, const body_status_component& body) {
            if (felt.flashing_) {
                flashes_.push_back({ent, felt.flash_color_, felt.get_flash_strength()});
                felt.flashing_ = felt.flash_left_ > 0.0f;
                felt.flash_left_ -= delta_time;
            }

            const bool pushed = math::length(felt.pending_push_) > math::epsilon;
            if (pushed && body.get_freeze_seconds_left() <= 0.0f) {
                pushes_.push_back({ent, felt.pending_push_});
                felt.pending_push_ = {0.0f, 0.0f, 0.0f};
                ++felt.pushes_;
            }

            if (felt.shake_ > 0.0f) {
                felt.shake_ = tuning_.shake_seconds > 0.0f
                    ? std::max(felt.shake_ - delta_time / tuning_.shake_seconds, 0.0f)
                    : 0.0f;
            }
        }
    );

    for (const auto& flash : flashes_) {
        show_(flash);
    }
    auto& physics = world_->system<ecs::physics_system>();
    for (const auto& push : pushes_) {
        physics.modify(push.fighter).add_external_impulse(push.impulse);
    }
}

}  // namespace vw::game
