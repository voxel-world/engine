export module vw.testbed:app;

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.gfx;
import vw.testbed.creative;

import :args;
import :camera;
import :probes.pipeline;
import :probes.streaming;
import :scene;
import :landmarks;

export namespace vw::testbed {

class testbed_app final : public gfx::app {
public:
    testbed_app(
        gfx::engine& eng,
        task_executor& executor,
        const arg_reader& args,
        const scene_factory& make_scene,
        const camera_factory& make_camera,
        game::world_options options,
        game::terrain_params params
    );
    ~testbed_app() override;

    testbed_app(const testbed_app&)                    = delete;
    auto operator=(const testbed_app&) -> testbed_app& = delete;
    testbed_app(testbed_app&&)                         = delete;
    auto operator=(testbed_app&&) -> testbed_app&      = delete;

    [[nodiscard]] auto is_bench_ready() const -> bool override;
    auto update(float32 delta_time) -> void override;
    auto render(float32 delta_time) -> void override;

    auto on_bench_sample() -> void override;
    auto collect_report(gfx::report& out) const -> void override;

    [[nodiscard]] auto engine() const -> gfx::engine& {
        return get_engine();
    }

    [[nodiscard]] auto world() const -> ecs::world&;
    [[nodiscard]] auto renderer() const -> gfx::renderer&;
    [[nodiscard]] auto camera() const -> gfx::camera&;

    [[nodiscard]] auto camera_controller() const -> gfx::free_camera_controller& {
        return *camera_controller_;
    }

    [[nodiscard]] auto grid() const -> ecs::world_grid& {
        return *world_grid_;
    }

    [[nodiscard]] auto terrain() const -> const game::overworld_tile_builder& {
        return *reference_terrain_;
    }

    [[nodiscard]] auto terrain_params() const -> const game::terrain_params& {
        return generator_params_;
    }

    [[nodiscard]] auto world_config() const -> const game::world_options& {
        return options_;
    }

    [[nodiscard]] auto probe_map() const -> std::expected<bool, std::string>;

    auto rebuild_terrain(game::terrain_params params) -> void;
    auto pin_viewer(int32 radius, std::optional<vec3f> center = {}, float32 reach = 0.0F) -> void;

    [[nodiscard]] auto world_units_per_voxel() const -> int32 {
        return generator_params_.world_units_per_voxel;
    }

    [[nodiscard]] auto altitude() const -> float32 {
        return bench_altitude_;
    }

    [[nodiscard]] auto camera_placed() const -> bool {
        return camera_placed_;
    }

    [[nodiscard]] auto world_ready() const -> bool {
        return world_ready_;
    }

    [[nodiscard]] auto streaming_settled() const -> bool;
    [[nodiscard]] auto world_waiting() const -> bool;

    [[nodiscard]] auto benching() const -> bool {
        return benching_;
    }

    [[nodiscard]] auto fly_sweep() const -> float32 {
        return fly_sweep_;
    }

    [[nodiscard]] auto fly_speed() const -> float32 {
        return fly_speed_;
    }

    [[nodiscard]] auto ring_radius_chunks() const -> float32 {
        return ring_radius_chunks_;
    }

    [[nodiscard]] auto ring_voxels_per_frame() const -> float32 {
        return ring_voxels_per_frame_;
    }

private:
    auto setup_world_grid(game::terrain_params params) -> void;
    auto install_terrain_(game::terrain_params params) -> void;
    [[nodiscard]] auto open_store_() -> std::shared_ptr<::vw::content::world_store>;
    auto dig_pit_() -> void;
    auto drop_layer_() -> void;
    auto place_bridge_() -> void;
    auto place_formation_(falling_shape shape) -> void;
    auto wake_nearby_() -> void;
    auto storage_ui_() -> void;
    auto register_debug_panels_() -> void;
    auto streaming_ui_() -> void;
    auto grass_ui_() -> void;
    auto lights_ui_() -> void;
    auto voxel_ui_() -> void;
    auto draw_creative_hud_() -> void;
    auto set_capture_(bool captured) -> void;
    auto loading_overlay_() -> void;
    auto apply_quality_(gfx::quality_tier tier) -> void;
    auto apply_view_reach_() -> void;
    auto try_place_camera() -> void;
    [[nodiscard]] auto scene_camera_() -> std::unique_ptr<camera_rig>;

    auto tick_day_night_(float32 delta_time) -> void;

    auto set_torch_(bool on) -> void;
    auto place_torch_(vec3i cell) -> void;
    auto clear_placed_torches_() -> void;
    auto tick_torch_(const vec3f& at) -> void;

    auto update_hovered_() -> void;
    auto draw_hover_() -> void;
    auto mark_lights_() -> void;
    auto handle_edit_(edit_action action) -> void;
    auto handle_mouse_press_(plat::mouse::buttons button) -> void;

    auto render_ui() -> void;
    auto handle_key_press(plat::keyboard::keys key) -> void;
    auto tick_shot_() -> void;
    [[nodiscard]] auto aimed_(camera_hint hint) const -> camera_hint;

    task_executor* executor_;
    std::unique_ptr<gfx::free_camera_controller> camera_controller_;
    ecs::world_grid* world_grid_ = nullptr;
    ecs::entity viewer_          = ecs::invalid_entity;
    struct viewer_anchor {
        std::optional<vec3f> center;
        int32 radius  = 0;
        float32 reach = 0.0F;
    };
    viewer_anchor viewer_anchor_;
    game::world_options options_;
    game::terrain_params generator_params_;
    std::unique_ptr<const game::overworld_tile_builder> reference_terrain_;
    std::shared_ptr<::vw::content::world_store> store_;
    std::optional<std::filesystem::path> world_dir_;
    bool no_generator_ = false;
    std::string storage_note_;
    std::string storage_action_;
    bool camera_placed_ = false;

    gfx::day_night_cycle day_night_;
    bool sun_in_bench_ = false;

    ecs::entity torch_ = ecs::invalid_entity;
    std::vector<ecs::entity> placed_torches_;
    float32 placed_range_ = 16.0F;

    creative_selection selection_;
    float32 edit_refused_seconds_ = 0.0F;
    voxel preview_{color_ids::gray[10]};
    bool interactive_   = false;
    bool scene_window_  = false;
    int32 state_bits_   = 1;
    int32 reach_voxels_ = 48;
    std::optional<voxel_pick> hovered_;

    gfx::quality_tier quality_ = gfx::default_quality;
    uint32 view_distance_      = ecs::default_view_distance;
    ecs::residency_shells shells_{};
    bool landmarks_       = false;
    float32 lod_distance_ = gfx::lod_base_chunks_behind_fog(ecs::default_view_distance);
    int32 lod_level_      = -1;

    float32 bench_altitude_ = 0.0f;
    std::optional<int32> ground_;
    mutable bool bench_ready_ = false;
    bool world_ready_         = false;
    bool benching_            = false;
    bool skips_fog_           = false;
    bool shows_lights_        = false;

    float32 fly_speed_             = 10000.0f;
    float32 fly_sweep_             = 0.0f;
    float32 ring_radius_chunks_    = 4.0f;
    float32 ring_voxels_per_frame_ = 2.0f;
    float32 quit_after_seconds_    = 0.0f;
    float32 dig_every_seconds_     = 0.0f;
    float32 since_dig_             = 0.0f;
    float32 checkpoint_seconds_    = ecs::checkpoint_writer::default_interval_seconds;
    float32 run_seconds_           = 0.0f;

    pipeline_probe pipeline_;
    streaming_probe streaming_;

    std::optional<std::filesystem::path> shot_path_;
    std::optional<float32> pitch_;
    std::optional<float32> yaw_;
    float32 lift_ = 0.0f;
    vec2f aside_{};
    int32 shot_frames_          = 0;
    int32 shot_frame_           = 0;
    int32 shot_requested_frame_ = 0;
    int32 shot_count_           = 1;
    int32 shots_taken_          = 0;
    bool shot_requested_        = false;

    std::unique_ptr<scene> scene_;

    std::unique_ptr<camera_rig> rig_;
};

}  // namespace vw::testbed
