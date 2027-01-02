export module vw.testbed:scenes.falling_cells;

import std;
import vw.core;
import vw.world;
import vw.gfx;
import vw.testbed.creative;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

class falling_cells_scene final : public scene {
public:
    falling_cells_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "falling-cells";
    }

    [[nodiscard]] auto default_camera() const -> camera_hint override {
        return framing_;
    }

    [[nodiscard]] auto is_ready() const -> bool override {
        return started_ || failed_;
    }

    auto on_world_ready() -> void override;
    auto tick(float32 delta_time) -> void override;
    auto on_bench_sample() -> void override;
    auto collect_report(gfx::report& out) const -> void override;
    auto ui() -> void override;

private:
    static constexpr int32 layer_radius = 4;

    [[nodiscard]] auto wide_layer_() const -> bool {
        return !formation_ && cells_ > 10000;
    }
    [[nodiscard]] auto layer_resident_() const -> bool;
    [[nodiscard]] auto fill_layer_(ecs::world_edit_transaction& edit, int32 y, voxel value) const
        -> bool;
    [[nodiscard]] auto lift_layer_() -> bool;
    [[nodiscard]] auto count_layer_(bool full_scan = false) const -> uint32;
    [[nodiscard]] auto landed_formation_() const -> bool;
    [[nodiscard]] auto repeat_formation_() -> bool;

    camera_hint framing_{};
    std::string_view shape_;
    std::optional<falling_formation> formation_;
    static constexpr uint64 preview_ticks = 120;
    int32 height_                         = 60;
    uint64 drop_moves_                    = 0;
    bool landed_                          = false;
    bool idle_                            = false;
    bool single_drop_                     = false;
    bool stagger_                         = false;
    bool stress_                          = false;
    int32 width_                          = 0;
    int32 depth_                          = 0;
    uint32 cells_                         = 0;
    uint32 period_                        = 0;
    bool started_                         = false;
    bool failed_                          = false;
    int32 floor_                          = 0;
    uint64 remaining_moves_               = 0;
    uint64 armed_at_                      = 0;
    uint64 started_at_                    = 0;
    uint64 wake_tick_                     = 0;
    uint64 starts_at_wake_                = 0;
    uint64 ticks_with_starts_             = 0;
    uint64 last_start_tick_               = 0;
    uint64 first_landing_tick_            = 0;
    uint64 completion_tick_               = 0;
    uint64 next_lift_                     = 0;
    uint64 lifts_                         = 0;
    uint64 expected_step_                 = 0;
    bool missed_                          = false;
    ecs::cell_simulation_stats baseline_{};
    ecs::cell_simulation_stats previous_{};
    ecs::cell_simulation_stats step_{};
    ecs::cell_simulation_stats peaks_{};
    ecs::cell_simulation_stats measured_{};
    uint64 moving_peak_              = 0;
    uint64 instances_peak_           = 0;
    uint64 instances_at_moving_peak_ = 0;
    uint64 samples_                  = 0;
    uint64 motion_steps_             = 0;
    uint64 smallest_step_            = 0;
    uint64 largest_step_             = 0;
    uint64 missed_steps_             = 0;
    uint64 mesh_lag_                 = 0;
    uint64 light_lag_                = 0;
    uint64 deferred_peak_            = 0;
    uint64 loading_frames_           = 0;
};

}  // namespace vw::testbed
