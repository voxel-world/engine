export module vw.game:moves.common;

import std;

import vw.core;
import vw.world;
import :commands;
import :humanoid.body;
import :control;

export namespace vw::game {

inline constexpr float32 longest_swing_seconds = 2.0f;

struct press_buffer final {
    auto hold(
        float32 seconds
    ) -> void {
        left_ = seconds;
    }

    auto forget() -> void {
        left_ = -1.0f;
    }

    auto age(
        float32 delta_time
    ) -> void {
        age_input_buffer(left_, delta_time);
    }

    [[nodiscard]] auto is_waiting() const -> bool {
        return left_ >= 0.0f;
    }

private:
    float32 left_ = -1.0f;
};

struct swing_track final {
    auto begin() -> void {
        swinging    = true;
        started     = false;
        seconds     = 0.0f;
        hit_window  = false;
        cancel_open = false;
    }

    auto end() -> void {
        swinging    = false;
        hit_window  = false;
        cancel_open = false;
    }

    auto hear(std::string_view event) -> void;
    [[nodiscard]] auto outlived(bool action_playing) -> bool;

    float32 seconds  = 0.0f;
    bool swinging    = false;
    bool started     = false;
    bool hit_window  = false;
    bool cancel_open = false;
};

struct move_context final {
    [[nodiscard]] auto grounded() const -> bool {
        return moving->air == air_state::ground;
    }

    const command_frame* frame = nullptr;
    control_heading heading;
    const body_status_component* status = nullptr;
    const locomotion_component* moving  = nullptr;
    body_orders_component* orders       = nullptr;
    const drive_tuning* drive           = nullptr;
    bool dodging                        = false;
    bool dodge_started                  = false;
    bool action_playing                 = false;
};

[[nodiscard]] auto move_context_of(
    ecs::world& w, ecs::entity fighter, const control_component& input
) -> move_context;

}  // namespace vw::game
