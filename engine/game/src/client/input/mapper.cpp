module vw.game.client;

import std;
import vw.core;
import vw.gfx.window;
import vw.world;

namespace vw::client {
using namespace ::vw::game;

auto to_input_action(
    game::command_action action
) -> input_action {
    switch (action) {
        case game::command_action::jump:
            return input_action::jump;
        case game::command_action::sprint:
            return input_action::sprint;
        case game::command_action::attack:
            return input_action::attack;
        case game::command_action::block:
            return input_action::block;
        case game::command_action::dodge:
            return input_action::dodge;
        case game::command_action::ability_1:
            return input_action::ability_1;
        case game::command_action::ability_2:
            return input_action::ability_2;
        case game::command_action::ability_3:
            return input_action::ability_3;
        case game::command_action::ability_class:
            return input_action::ability_class;
        case game::command_action::interact:
            return input_action::interact;
        case game::command_action::pocket_1:
            return input_action::pocket_1;
        case game::command_action::pocket_2:
            return input_action::pocket_2;
        case game::command_action::pocket_3:
            return input_action::pocket_3;
        case game::command_action::pocket_4:
            return input_action::pocket_4;
    }
    std::unreachable();
}

auto to_command_frame(
    const input_frame& frame
) -> game::command_frame {
    game::command_frame made{
        .tick               = frame.tick,
        .move_forward       = frame.move_forward,
        .move_right         = frame.move_right,
        .look_yaw_degrees   = frame.look_yaw_degrees,
        .look_pitch_degrees = frame.look_pitch_degrees,
        .aim_origin         = frame.aim_origin,
        .focus              = frame.focus
    };
    for (std::size_t i = 0; i < game::command_action_count; ++i) {
        const auto action = static_cast<game::command_action>(i);
        const auto input  = to_input_action(action);
        if (frame.is_held(input))
            made.held |= game::action_bit(action);
        if (frame.was_pressed(input))
            made.pressed |= game::action_bit(action);
        if (frame.was_released(input))
            made.released |= game::action_bit(action);
    }
    return made;
}

auto action_bit(
    game::command_action action
) -> input_action_mask {
    return action_bit(to_input_action(action));
}

auto from_command_frame(
    const game::command_frame& frame
) -> input_frame {
    input_frame made{
        .tick               = frame.tick,
        .move_forward       = frame.move_forward,
        .move_right         = frame.move_right,
        .look_yaw_degrees   = frame.look_yaw_degrees,
        .look_pitch_degrees = frame.look_pitch_degrees,
        .aim_origin         = frame.aim_origin,
        .focus              = frame.focus
    };
    for (std::size_t i = 0; i < game::command_action_count; ++i) {
        const auto action = static_cast<game::command_action>(i);
        if (frame.is_held(action))
            made.held |= client::action_bit(action);
        if (frame.was_pressed(action))
            made.pressed |= client::action_bit(action);
        if (frame.was_released(action))
            made.released |= client::action_bit(action);
    }
    return made;
}

auto bound_input(
    const input_bindings& bindings, game::command_action action
) -> std::string_view {
    return bound_input(bindings, to_input_action(action));
}

auto default_input_bindings() -> input_bindings {
    using keyboard::keys;

    return {
        .key_actions =
            {
                {keys::SPACE, input_action::jump},
                {keys::LEFT_SHIFT, input_action::sprint},
                {keys::LEFT_CONTROL, input_action::dodge},
                {keys::Q, input_action::ability_1},
                {keys::E, input_action::ability_2},
                {keys::R, input_action::ability_3},
                {keys::Z, input_action::ability_class},
                {keys::F, input_action::interact},
                {keys::TAB, input_action::inventory},
                {keys::C, input_action::compass},
                {keys::KEY_1, input_action::pocket_1},
                {keys::KEY_2, input_action::pocket_2},
                {keys::KEY_3, input_action::pocket_3},
                {keys::KEY_4, input_action::pocket_4},
            },
        .button_actions =
            {
                {mouse::buttons::LEFT, input_action::attack},
                {mouse::buttons::RIGHT, input_action::block},
            },
        .key_moves = {
            {keys::W, move_direction::forward},
            {keys::S, move_direction::back},
            {keys::A, move_direction::left},
            {keys::D, move_direction::right},
        },
    };
}

auto bound_input(
    const input_bindings& bindings, input_action action
) -> std::string_view {
    const auto key = std::ranges::find(bindings.key_actions, action, &key_action_binding::action);
    if (key != bindings.key_actions.end()) {
        return keyboard::key_name(key->key);
    }
    const auto button =
        std::ranges::find(bindings.button_actions, action, &button_action_binding::action);
    if (button != bindings.button_actions.end()) {
        return mouse::button_name(button->button);
    }
    return {};
}

input_mapper::input_mapper(
    input_bindings bindings, input_settings settings
)
    : bindings_{std::move(bindings)}
    , settings_{settings}
    , look_yaw_degrees_{settings.initial_look_yaw_degrees}
    , look_pitch_degrees_{settings.initial_look_pitch_degrees} {}

auto input_mapper::held_actions_() const -> input_action_mask {
    input_action_mask held = 0;

    for (const auto& binding : bindings_.key_actions) {
        if (keys_down_[std::to_underlying(binding.key)]) {
            held |= action_bit(binding.action);
        }
    }
    for (const auto& binding : bindings_.button_actions) {
        if (buttons_down_[std::to_underlying(binding.button)]) {
            held |= action_bit(binding.action);
        }
    }
    return held;
}

auto input_mapper::note_edges_(
    input_action_mask before
) -> void {
    const input_action_mask after = held_actions_();

    pressed_ |= after & ~before;
    released_ |= before & ~after;
}

auto input_mapper::key(
    keyboard::keys key, bool down
) -> void {
    const input_action_mask before      = held_actions_();
    keys_down_[std::to_underlying(key)] = down;
    note_edges_(before);
}

auto input_mapper::button(
    mouse::buttons button, bool down
) -> void {
    const input_action_mask before            = held_actions_();
    buttons_down_[std::to_underlying(button)] = down;
    note_edges_(before);
}

auto input_mapper::cursor_at(
    float64 x, float64 y
) -> void {
    if (cursor_known_) {
        const auto delta_x = static_cast<float32>(x - cursor_x_);
        const auto delta_y = static_cast<float32>(y - cursor_y_);

        look_yaw_degrees_ += delta_x * settings_.look_degrees_per_count;
        look_pitch_degrees_ = math::clamp(
            look_pitch_degrees_ - (delta_y * settings_.look_degrees_per_count),
            settings_.look_pitch_min_degrees,
            settings_.look_pitch_max_degrees
        );
    }

    cursor_x_     = x;
    cursor_y_     = y;
    cursor_known_ = true;
}

auto input_mapper::drop_cursor() -> void {
    cursor_known_ = false;
}

auto input_mapper::scroll(
    float32 delta
) -> void {
    zoom_delta_ += delta;
}

auto input_mapper::release_all() -> void {
    const input_action_mask before = held_actions_();

    keys_down_.fill(false);
    buttons_down_.fill(false);

    pressed_ = 0;
    released_ |= before;
}

auto input_mapper::aim_from(
    const vec3f& origin
) -> void {
    aim_origin_ = origin;
}

auto input_mapper::focus_on(
    ecs::entity target
) -> void {
    focus_ = target;
}

auto input_mapper::peek_frame() const -> input_frame {
    input_frame frame{
        .look_yaw_degrees   = look_yaw_degrees_,
        .look_pitch_degrees = look_pitch_degrees_,
        .held               = held_actions_(),
        .pressed            = pressed_,
        .released           = released_,
        .aim_origin         = aim_origin_,
        .focus              = focus_,
    };

    for (const auto& binding : bindings_.key_moves) {
        if (!keys_down_[std::to_underlying(binding.key)]) {
            continue;
        }
        switch (binding.direction) {
            case move_direction::forward:
                frame.move_forward += 1.0f;
                break;
            case move_direction::back:
                frame.move_forward -= 1.0f;
                break;
            case move_direction::right:
                frame.move_right += 1.0f;
                break;
            case move_direction::left:
                frame.move_right -= 1.0f;
                break;
        }
    }

    const float32 length_squared =
        (frame.move_forward * frame.move_forward) + (frame.move_right * frame.move_right);
    if (length_squared > 0.0f) {
        const float32 inverse_length = 1.0f / std::sqrt(length_squared);
        frame.move_forward *= inverse_length;
        frame.move_right *= inverse_length;
    }

    return frame;
}

auto input_mapper::take_frame() -> input_frame {
    const input_frame frame = peek_frame();
    pressed_                = 0;
    released_               = 0;
    return frame;
}

auto input_mapper::take_zoom() -> float32 {
    return std::exchange(zoom_delta_, 0.0f);
}

auto input_mapper::bindings() const -> const input_bindings& {
    return bindings_;
}

auto input_mapper::set_bindings(
    input_bindings bindings
) -> void {
    release_all();
    bindings_ = std::move(bindings);
}

auto input_mapper::settings() -> input_settings& {
    return settings_;
}

}  // namespace vw::client
