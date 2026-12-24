export module vw.testbed:app;

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.gfx;

import :args;
import :camera;
import :probes.pipeline;
import :probes.streaming;
import :scene;
import :landmarks;

export namespace vw::testbed {

enum class edit_tool : int32 {
    none = 0,
    place,
    remove,
    state,
    torch,
};

struct voxel_choice {
    const char* name;
    voxel id;
};

constexpr std::array<voxel_choice, 15> voxel_menu{{
    {"amber lamp (light 14)", voxel{color_ids::amber[8], material_ids::lamp}},
    {"blue lamp (light 14)", voxel{color_ids::blue[8], material_ids::lamp}},
    {"green lamp (light 14)", voxel{color_ids::green[8], material_ids::lamp}},
    {"purple lamp (light 14)", voxel{color_ids::purple[8], material_ids::lamp}},
    {"white lamp (light 14)", voxel{color_ids::white, material_ids::lamp}},
    {"fire (light 16)", voxel{color_ids::amber[9], material_ids::fire}},
    {"lava (light 12)", voxel{color_ids::red[8], material_ids::lava}},
    {"crystal (glows)", voxel{color_ids::blue[8], material_ids::glow}},
    {"leaves (sway)", voxel{color_ids::green[4], material_ids::leaves}},
    {"stone", color_ids::gray[10]},
    {"dark stone", color_ids::gray[4]},
    {"grass", color_ids::green[10]},
    {"dirt", color_ids::brown[4]},
    {"sand", color_ids::brown[8]},
    {"white", color_ids::white},
}};

struct voxel_pick {
    vec3i solid_voxel_pos;
    vec3i empty_voxel_pos;
};

class testbed_app final : public gfx::app {
public:
    testbed_app(
        gfx::engine& eng,
        task_executor& executor,
        const arg_reader& args,
        const scene_factory& make_scene,
        const camera_factory& make_camera
    );
    ~testbed_app() override;

    testbed_app(const testbed_app&)                    = delete;
    auto operator=(const testbed_app&) -> testbed_app& = delete;
    testbed_app(testbed_app&&)                         = delete;
    auto operator=(testbed_app&&) -> testbed_app&      = delete;

    [[nodiscard]] auto is_bench_ready() const -> bool override;
    auto update(float32 delta_time) -> void override;
    auto render(float32 delta_time) -> void override;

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

    auto rebuild_terrain(game::terrain_params params) -> void;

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

    auto drop_emitter(voxel id, int32 radius) -> void;

private:
    auto setup_world_grid() -> void;
    auto install_terrain_(game::terrain_params params) -> void;
    [[nodiscard]] auto open_store_() -> std::shared_ptr<::vw::content::world_store>;
    auto dig_pit_() -> void;
    auto build_tower_() -> void;
    auto storage_ui_() -> void;
    auto quality_ui_() -> void;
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

    [[nodiscard]] auto pick_voxel_() const -> std::optional<voxel_pick>;
    auto update_hovered_() -> void;
    auto draw_hover_() -> void;
    auto mark_lights_() -> void;
    auto apply_tool_() -> void;

    auto render_ui() -> void;
    auto handle_key_press(plat::keyboard::keys key) -> void;
    auto tick_shot_() -> void;
    [[nodiscard]] auto aimed_(camera_hint hint) const -> camera_hint;

    task_executor* executor_;
    std::unique_ptr<gfx::free_camera_controller> camera_controller_;
    ecs::world_grid* world_grid_ = nullptr;
    ecs::entity viewer_          = ecs::invalid_entity;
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
    bool sun_pinned_   = false;

    std::string drop_status_;
    ecs::entity torch_ = ecs::invalid_entity;
    std::vector<ecs::entity> placed_torches_;
    float32 placed_range_ = 16.0F;

    edit_tool tool_     = edit_tool::none;
    int32 place_choice_ = 0;
    int32 state_bits_   = 1;
    int32 reach_voxels_ = 48;
    int32 edit_clicks_  = 0;
    std::optional<voxel_pick> hovered_;

    gfx::quality_tier quality_ = gfx::default_quality;
    uint32 view_distance_      = ecs::default_view_distance;
    ecs::residency_shells shells_{};
    bool islands_         = false;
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
