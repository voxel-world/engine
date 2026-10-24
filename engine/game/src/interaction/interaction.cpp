module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

namespace {

auto ray_enters(const vec3f& from, const vec3f& along, const vec3f& low, const vec3f& high)
    -> std::optional<float32> {
    float32 enters = 0.0f;
    float32 leaves = std::numeric_limits<float32>::max();
    const std::array<std::array<float32, 4>, 3> axes{{
        {from.x, along.x, low.x, high.x},
        {from.y, along.y, low.y, high.y},
        {from.z, along.z, low.z, high.z},
    }};
    for (const auto& [start, step, least, most] : axes) {
        if (std::abs(step) < 1.0e-6f) {
            if (start < least || start > most) {
                return std::nullopt;
            }
            continue;
        }
        const float32 one = (least - start) / step;
        const float32 two = (most - start) / step;
        enters            = std::max(enters, std::min(one, two));
        leaves            = std::min(leaves, std::max(one, two));
    }
    return enters <= leaves ? std::optional{enters} : std::nullopt;
}

}  // namespace

interaction_system::interaction_system(
    ecs::world& w
)
    : world_{&w} {}

// см. docs/ENGINE.md#взаимодействие
auto interaction_system::update(float32) -> void {
    uses_.clear();
    world_->for_each<control_component>([&](ecs::entity actor, const control_component& input) {
        const input_frame& frame = input.get_frame();
        if (!frame.was_pressed(input_action::interact)) {
            return;
        }
        ecs::entity target = frame.focus;
        if (!target.is_valid()) {
            target = focus_of(actor, frame);
        } else if (!still_reaches_(actor, target)) {
            target = ecs::invalid_entity;
        }
        if (target.is_valid()) {
            uses_.push_back({.actor = actor, .target = target});
            world_->post_tick_event(interaction_use{.actor = actor, .target = target});
        }
    });
}

auto interaction_system::offer(
    ecs::entity target, float32 reach
) -> void {
    interactable_component offered;
    offered.reach_ = std::max(reach, 0.0f);
    world_->modify(target).with<interactable_component>(std::move(offered));
}

auto interaction_system::standing_of_(
    ecs::entity actor
) const -> const ecs::transform_component* {
    const auto* body = world_->try_get<humanoid_component>(actor);
    if (body != nullptr && body->is_dead()) {
        return nullptr;
    }
    return world_->try_get<ecs::transform_component>(actor);
}

auto interaction_system::reaches_(
    const vec3f& from,
    const interactable_component& offered,
    const ecs::transform_component& placed
) const -> bool {
    const float32 reach = offered.get_reach() > 0.0f ? offered.get_reach() : tuning_.reach;
    const vec3f spot    = placed.get_position();
    const vec3f stands_by{from.x, std::clamp(spot.y, from.y, from.y + tuning_.eye_height), from.z};
    const vec3f gap = spot - stands_by;
    return math::dot(gap, gap) <= reach * reach;
}

auto interaction_system::still_reaches_(
    ecs::entity actor, ecs::entity target
) const -> bool {
    const auto* stands  = standing_of_(actor);
    const auto* offered = world_->try_get<interactable_component>(target);
    const auto* placed  = world_->try_get<ecs::transform_component>(target);
    return target != actor && stands != nullptr && offered != nullptr && placed != nullptr &&
        reaches_(stands->get_position(), *offered, *placed);
}

auto interaction_system::focus_of(
    ecs::entity actor, const input_frame& frame
) const -> ecs::entity {
    const auto* stands = standing_of_(actor);
    if (stands == nullptr) {
        return ecs::invalid_entity;
    }
    const vec3f from = stands->get_position();
    const vec3f eye  = frame.aim_origin.value_or(from + vec3f{0.0f, tuning_.eye_height, 0.0f});
    const vec3f look = frame.look_direction();

    ecs::entity aimed   = ecs::invalid_entity;
    float32 aimed_along = std::numeric_limits<float32>::max();
    ecs::entity beside  = ecs::invalid_entity;
    float32 beside_turn = std::cos(math::radians(tuning_.aim_cone_degrees));
    world_->for_each<interactable_component, ecs::transform_component>(
        [&](ecs::entity target, const interactable_component& offered, const ecs::transform_component& placed) {
            if (target == actor || !reaches_(from, offered, placed)) {
                return;
            }
            vec3f centre = placed.get_position();
            vec3f half{tuning_.aim_slack, tuning_.aim_slack, tuning_.aim_slack};
            if (const auto* box = ecs::body_box_of(*world_, target)) {
                centre = centre + math::rotation_matrix(placed.get_rotation()) * box->position;
                half   = half + (box->size * 0.5f);
            }
            const auto along = ray_enters(eye, look, centre - half, centre + half);
            if (along && *along < aimed_along) {
                aimed       = target;
                aimed_along = *along;
            }
            const vec3f towards  = centre - eye;
            const float32 length = math::length(towards);
            const float32 turn   = length > math::epsilon ? math::dot(towards, look) / length : 1.0f;
            if (turn >= beside_turn) {
                beside      = target;
                beside_turn = turn;
            }
        }
    );
    return aimed.is_valid() ? aimed : beside;
}

}  // namespace vw::game
