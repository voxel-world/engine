module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

control_system::control_system(
    ecs::world& w
)
    : world_{&w} {}

auto control_system::mapper() -> input_mapper& {
    return mapper_;
}

auto control_system::control_locally(
    ecs::entity ent
) -> void {
    local_ = ent;
    if (ent.is_valid() && !world_->has<control_component>(ent)) {
        world_->modify(ent).with<control_component>();
    }
}

auto control_system::locally_controlled() const -> ecs::entity {
    return local_;
}

auto control_system::submit(
    ecs::entity ent, const input_frame& frame
) -> void {
    if (auto* input = world_->try_get<control_component>(ent)) {
        const input_action_mask pressed  = input->has_incoming_ ? input->incoming_.pressed : 0;
        const input_action_mask released = input->has_incoming_ ? input->incoming_.released : 0;
        input->incoming_           = frame;
        input->incoming_.pressed  |= pressed;
        input->incoming_.released |= released;
        input->has_incoming_       = true;
    }
}

auto control_system::aim_from(
    ecs::entity ent, const vec3f& origin
) -> void {
    if (auto* input = world_->try_get<control_component>(ent)) {
        input->aim_origin_ = origin;
    }
}

auto control_system::update(
    float32 delta_time
) -> void {
    submit(local_, mapper_.take_frame());

    world_->for_each<control_component>([delta_time](ecs::entity, control_component& input) {
        auto& frame = input.frame_;

        if (input.has_incoming_) {
            frame               = input.incoming_;
            input.has_incoming_ = false;
        } else {
            frame.pressed    = 0;
            frame.released   = 0;
            frame.zoom_delta = 0.0f;
        }

        for (std::size_t i = 0; i < input_action_count; ++i) {
            const auto action = static_cast<input_action>(i);
            auto& seconds     = input.hold_seconds_[i];

            if (frame.was_pressed(action)) {
                seconds = 0.0f;
            } else if (frame.is_held(action)) {
                seconds += delta_time;
            } else if (!frame.was_released(action)) {
                seconds = 0.0f;
            }
        }
    });
}

}  // namespace vw::game
