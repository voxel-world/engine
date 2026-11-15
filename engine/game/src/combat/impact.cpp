module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {

impact_system::impact_system(
    ecs::world& w
)
    : world_{&w} {}

auto impact_system::felt_by_(
    ecs::entity fighter
) -> impact_component* {
    if (!world_->has<humanoid_rig_component>(fighter)) {
        return nullptr;
    }
    if (!world_->has<impact_component>(fighter)) {
        world_->modify(fighter).with<impact_component>();
    }
    return world_->registry().try_get<impact_component>(fighter);
}

auto impact_system::update(
    float32
) -> void {
    auto& reactions = world_->system<humanoid_reaction_system>();

    for (const auto& outcome : world_->tick_events<blow_outcome>(blow_cursor_)) {
        const bool heavy =
            std::to_underlying(outcome.power) >= std::to_underlying(strike_power::heavy);
        const float32 stop = (heavy ? tuning_.heavy_stop_seconds : tuning_.light_stop_seconds) *
            (outcome.crit ? tuning_.crit_stop_scale : 1.0f);

        reactions.freeze(outcome.target, stop);
        if (!outcome.ranged) {
            reactions.freeze(outcome.attacker, stop);
        }

        const bool turned_away = outcome.result == blow_result::blocked ||
            outcome.result == blow_result::parried || outcome.result == blow_result::guard_broken;
        if (auto* felt = felt_by_(outcome.target)) {
            const auto* own   = world_->try_get<ecs::transform_component>(outcome.attacker);
            const auto* their = world_->try_get<ecs::transform_component>(outcome.target);
            if (outcome.push > 0.0f && !turned_away && own != nullptr && their != nullptr) {
                vec3f away = their->get_position() - own->get_position();
                away.y     = 0.0f;
                if (math::length(away) > math::epsilon) {
                    felt->pending_push = math::normalize(away) * outcome.push;
                }
            }
        }
    }

    pushes_.clear();
    world_->registry().for_each<impact_component, body_status_component>(
        [&](ecs::entity ent, impact_component& felt, const body_status_component& body) {
            const bool pushed = math::length(felt.pending_push) > math::epsilon;
            if (pushed && body.freeze_left <= 0.0f) {
                pushes_.push_back({ent, felt.pending_push});
                felt.pending_push = {0.0f, 0.0f, 0.0f};
                ++felt.pushes;
            }
        }
    );

    for (const auto& push : pushes_) {
        world_->edit<ecs::rigid_body_component>(push.fighter).impulse += push.impulse;
    }
}

}  // namespace vw::game
