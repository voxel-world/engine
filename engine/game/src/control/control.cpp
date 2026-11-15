module vw.game;
import std;
import vw.core;
import vw.world;
namespace vw::game {
control_system::control_system(
    ecs::world& w
)
    : world_{&w} {}
auto control_system::submit(
    ecs::entity ent, const command_frame& frame
) -> void {
    if (auto* input = world_->registry().try_get<control_component>(ent)) {
        input->incoming.push_back(frame);
    }
}

auto control_system::update(
    float32
) -> void {
    const uint64 tick = world_->tick_count();
    world_->registry().for_each<control_component>([tick](ecs::entity, control_component& input) {
        auto& frame                  = input.frame;
        auto& queue                  = input.incoming;
        command_action_mask pressed  = 0;
        command_action_mask released = 0;
        std::size_t kept             = 0;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            if (queue[i].tick > tick) {
                queue[kept++] = queue[i];
                continue;
            }
            pressed |= queue[i].pressed;
            released |= queue[i].released;
            frame = queue[i];
        }
        queue.resize(kept);
        frame.tick     = tick;
        frame.pressed  = pressed;
        frame.released = released;

        for (std::size_t i = 0; i < command_action_count; ++i) {
            const auto action = static_cast<command_action>(i);
            auto& ticks       = input.held_ticks[i];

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
