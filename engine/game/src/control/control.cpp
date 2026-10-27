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
        input->incoming_.push_back(frame);
    }
}

// см. docs/ENGINE.md#взгляд-на-момент-тика
auto control_system::look_at_tick_(
    input_frame& frame
) -> void {
    const float64 now = world_->elapsed_seconds();
    if (now != latest_.seconds) {
        earlier_ = latest_;
        latest_  = {.seconds = now, .yaw = frame.look_yaw_degrees, .pitch = frame.look_pitch_degrees};
    }
    const float64 span = latest_.seconds - earlier_.seconds;
    if (earlier_.seconds < 0.0 || span <= 0.0) {
        return;
    }
    const float64 moment = now - static_cast<float64>(world_->tick_lag_seconds());
    const auto share     = static_cast<float32>(std::clamp((moment - earlier_.seconds) / span, 0.0, 1.0));
    frame.look_yaw_degrees   = earlier_.yaw + ((latest_.yaw - earlier_.yaw) * share);
    frame.look_pitch_degrees = earlier_.pitch + ((latest_.pitch - earlier_.pitch) * share);
}

// см. docs/ENGINE.md#кадр-ввода
auto control_system::update(float32) -> void {
    const uint64 tick = world_->tick_count();
    input_frame local = mapper_.take_frame();
    local.tick        = tick;
    look_at_tick_(local);
    submit(local_, local);

    world_->for_each<control_component>([tick](ecs::entity, control_component& input) {
        auto& frame                = input.frame_;
        auto& queue                = input.incoming_;
        input_action_mask pressed  = 0;
        input_action_mask released = 0;
        std::size_t kept           = 0;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            if (queue[i].tick > tick) {
                queue[kept++] = queue[i];
                continue;
            }
            pressed  |= queue[i].pressed;
            released |= queue[i].released;
            frame     = queue[i];
        }
        queue.resize(kept);
        frame.tick     = tick;
        frame.pressed  = pressed;
        frame.released = released;

        for (std::size_t i = 0; i < input_action_count; ++i) {
            const auto action = static_cast<input_action>(i);
            auto& ticks       = input.hold_ticks_[i];

            if (frame.was_pressed(action)) {
                ticks = 0;
            } else if (frame.is_held(action)) {
                ++ticks;
            } else if (!frame.was_released(action)) {
                ticks = 0;
            }
        }
    });
}

}  // namespace vw::game
