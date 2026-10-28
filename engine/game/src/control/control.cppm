export module vw.game:control;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :input.mapper;

// см. docs/ENGINE.md#удержание
export namespace vw::game {

class control_system;

struct control_component final {
    [[nodiscard]] auto get_frame() const -> const input_frame& {
        return frame_;
    }

    [[nodiscard]] auto hold_ticks(input_action action) const -> uint32 {
        return hold_ticks_[std::to_underlying(action)];
    }

    [[nodiscard]] auto hold_seconds(input_action action) const -> float32 {
        return static_cast<float32>(hold_ticks(action)) * ecs::world::tick_seconds;
    }

private:
    friend class control_system;

    input_frame frame_;
    std::vector<input_frame> incoming_;

    std::array<uint32, input_action_count> hold_ticks_{};
};

class control_system final {
public:
    static constexpr std::string_view system_name = "control";

    explicit control_system(ecs::world& w);

    static constexpr float32 turn_shown_fade_seconds = 0.1f;
    static constexpr float32 turn_shown_full_degrees = 1.0f;
    static constexpr float32 turn_shown_none_degrees = 5.0f;

    auto update(float32 delta_time) -> void;
    // см. docs/ENGINE.md#доворот-к-взгляду
    auto show(float32 frame_seconds) -> void;

    [[nodiscard]] auto mapper() -> input_mapper&;

    auto control_locally(ecs::entity ent) -> void;
    [[nodiscard]] auto locally_controlled() const -> ecs::entity;

    // см. docs/ENGINE.md#кадр-ввода
    auto submit(ecs::entity ent, const input_frame& frame) -> void;

private:
    struct look_sample final {
        float64 seconds = -1.0;
        float32 yaw     = 0.0f;
        float32 pitch   = 0.0f;
    };

    auto look_at_tick_(input_frame& frame) -> void;
    auto turn_shown_(float32 frame_seconds) -> void;
    [[nodiscard]] auto behind_degrees_() const -> float32;

    ecs::world* world_;
    input_mapper mapper_;
    ecs::entity local_ = ecs::invalid_entity;
    look_sample earlier_;
    look_sample latest_;
    float32 tick_look_ = 0.0f;
    float32 tick_stride_ = 0.0f;
    float32 turn_weight_         = 0.0f;
    float32 last_behind_degrees_ = 0.0f;
    bool turn_locked_            = false;
};

}  // namespace vw::game
