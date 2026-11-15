export module vw.game.client:control;

import vw.game;
import std;

import vw.core;
import vw.world;
import :input.mapper;

namespace vw::client {
using namespace ::vw::game;
}

export namespace vw::client {

class local_control_system final {
public:
    static constexpr std::string_view system_name = "local_control";

    explicit local_control_system(ecs::world& w);

    static constexpr float32 look_report_seconds     = 0.008f;
    static constexpr float32 look_delay_most_seconds = 0.025f;
    static constexpr float32 look_still_seconds      = 0.05f;

    auto update(float32 delta_time) -> void;
    auto show(float32 frame_seconds) -> void;

    [[nodiscard]] auto mapper() -> input_mapper&;

    auto control_locally(ecs::entity ent) -> void;
    [[nodiscard]] auto locally_controlled() const -> ecs::entity;

    auto submit(ecs::entity ent, const input_frame& frame) -> void;
    auto submit(ecs::entity ent, const game::command_frame& frame) -> void;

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

}  // namespace vw::client
