export module vw.game:commands;

import std;
import vw.core;
import vw.world;

export namespace vw::game {

enum class command_action : uint8 {
    jump,
    sprint,
    attack,
    block,
    dodge,
    ability_1,
    ability_2,
    ability_3,
    ability_class,
    interact,
    pocket_1,
    pocket_2,
    pocket_3,
    pocket_4,
};

inline constexpr std::size_t command_action_count =
    std::to_underlying(command_action::pocket_4) + 1;

inline constexpr std::array<std::string_view, command_action_count> command_action_names{
    "jump",
    "sprint",
    "attack",
    "block",
    "dodge",
    "ability_1",
    "ability_2",
    "ability_3",
    "ability_class",
    "interact",
    "pocket_1",
    "pocket_2",
    "pocket_3",
    "pocket_4",
};

[[nodiscard]] constexpr auto command_action_name(
    command_action action
) -> std::string_view {
    return command_action_names[std::to_underlying(action)];
}

[[nodiscard]] constexpr auto command_action_from_name(
    std::string_view name
) -> std::optional<command_action> {
    for (std::size_t i = 0; i < command_action_count; ++i) {
        if (command_action_names[i] == name) {
            return static_cast<command_action>(i);
        }
    }
    return std::nullopt;
}

using command_action_mask = uint32;

[[nodiscard]] constexpr auto action_bit(
    command_action action
) -> command_action_mask {
    return command_action_mask{1} << std::to_underlying(action);
}

struct command_frame {
    uint64 tick                = 0;
    float32 move_forward       = 0.0f;
    float32 move_right         = 0.0f;
    float32 look_yaw_degrees   = 0.0f;
    float32 look_pitch_degrees = 0.0f;

    command_action_mask held     = 0;
    command_action_mask pressed  = 0;
    command_action_mask released = 0;

    std::optional<vec3f> aim_origin;
    ecs::entity focus = ecs::invalid_entity;

    [[nodiscard]] constexpr auto is_held(
        command_action action
    ) const -> bool {
        return (held & action_bit(action)) != 0;
    }

    [[nodiscard]] constexpr auto was_pressed(
        command_action action
    ) const -> bool {
        return (pressed & action_bit(action)) != 0;
    }

    [[nodiscard]] constexpr auto was_released(
        command_action action
    ) const -> bool {
        return (released & action_bit(action)) != 0;
    }

    [[nodiscard]] auto look_forward_flat() const -> vec3f {
        const float32 yaw = math::radians(look_yaw_degrees);
        return {std::sin(yaw), 0.0f, std::cos(yaw)};
    }

    [[nodiscard]] auto look_direction() const -> vec3f {
        const float32 yaw   = math::radians(look_yaw_degrees);
        const float32 pitch = math::radians(look_pitch_degrees);
        return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    }

    [[nodiscard]] auto look_right_flat() const -> vec3f {
        const float32 yaw = math::radians(look_yaw_degrees);
        return {std::cos(yaw), 0.0f, -std::sin(yaw)};
    }
};

}  // namespace vw::game
