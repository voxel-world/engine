export module vw.game:control;

import std;
import vw.core;
import vw.world;
import :commands;

export namespace vw::game {

class control_system;

struct control_component final {
    using written_by = control_system;

    [[nodiscard]] auto hold_ticks(
        command_action action
    ) const -> uint32 {
        return held_ticks[std::to_underlying(action)];
    }

    [[nodiscard]] auto hold_seconds(
        command_action action
    ) const -> float32 {
        return static_cast<float32>(hold_ticks(action)) * ecs::world::tick_seconds;
    }

    command_frame frame;
    std::vector<command_frame> incoming;

    std::array<uint32, command_action_count> held_ticks{};
};

class control_system final {
public:
    static constexpr std::string_view system_name = "control";
    explicit control_system(ecs::world& w);
    auto update(float32 delta_time) -> void;
    auto submit(ecs::entity ent, const command_frame& frame) -> void;

private:
    ecs::world* world_;
};
}  // namespace vw::game
