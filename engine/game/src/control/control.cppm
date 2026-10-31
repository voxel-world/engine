export module vw.game:control;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :input.mapper;

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
export namespace vw::game {

class control_system;

struct control_component final {
    using written_by = control_system;

    [[nodiscard]] auto hold_ticks(
        input_action action
    ) const -> uint32 {
        return held_ticks[std::to_underlying(action)];
    }

    [[nodiscard]] auto hold_seconds(
        input_action action
    ) const -> float32 {
        return static_cast<float32>(hold_ticks(action)) * ecs::world::tick_seconds;
    }

    input_frame frame;
    std::vector<input_frame> incoming;

    std::array<uint32, input_action_count> held_ticks{};
};

class control_system final {
public:
    static constexpr std::string_view system_name = "control";

    explicit control_system(ecs::world& w);

    static constexpr float32 look_report_seconds     = 0.008f;
    static constexpr float32 look_delay_most_seconds = 0.025f;
    static constexpr float32 look_still_seconds      = 0.05f;

    auto update(float32 delta_time) -> void;
    // см. docs/architecture/app-loop.md#цикл-приложений
    auto show(float32 frame_seconds) -> void;

    [[nodiscard]] auto mapper() -> input_mapper&;

    auto control_locally(ecs::entity ent) -> void;
    [[nodiscard]] auto locally_controlled() const -> ecs::entity;

    // см. docs/architecture/game-controls.md#ввод-движение-и-камера
    auto submit(ecs::entity ent, const input_frame& frame) -> void;

    // см. docs/architecture/app-loop.md#цикл-приложений
    [[nodiscard]] auto shown_look_yaw_degrees() const -> float32;
    [[nodiscard]] auto shown_look_pitch_degrees() const -> float32;

private:
    struct look_sample final {
        float64 seconds = 0.0;
        float32 yaw     = 0.0f;
        float32 pitch   = 0.0f;
    };

    static constexpr std::size_t look_samples_kept = 16;

    auto note_look_() -> void;
    [[nodiscard]] auto look_at_(float64 seconds) const -> look_sample;
    [[nodiscard]] auto look_sample_(std::size_t back) const -> const look_sample&;

    ecs::world* world_;
    input_mapper mapper_;
    ecs::entity local_ = ecs::invalid_entity;
    std::array<look_sample, look_samples_kept> looks_{};
    std::size_t look_count_       = 0;
    std::size_t look_next_        = 0;
    float32 look_report_          = look_report_seconds;
    float64 look_frame_seconds_   = 0.0;
    float64 look_framed_seconds_  = 0.0;
    float64 look_changed_seconds_ = 0.0;
    look_sample prior_tick_look_;
    look_sample tick_look_;
    bool ticked_ = false;
};

}  // namespace vw::game
