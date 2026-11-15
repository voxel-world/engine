export module vw.testbed:scenes.voxel_edits;

import std;

import vw.core;
import vw.gfx;
import :app;
import :args;
import :scene;

export namespace vw::testbed {

class voxel_edits_scene final : public scene {
public:
    voxel_edits_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "voxel-edits";
    }

    [[nodiscard]] auto default_camera() const -> camera_hint override;

    auto on_world_ready() -> void override;
    auto tick(float32 delta_time) -> void override;
    auto collect_report(gfx::report& out) const -> void override;
    auto ui() -> void override;

private:
    std::optional<camera_hint> framing_;

    static constexpr int32 side  = 32;
    static constexpr int32 cells = side * side * side;

    auto start_() -> void;
    auto choose_top_() -> bool;
    [[nodiscard]] auto target_chunk_count_() const -> uint64;

    int32 per_frame_ = 1;

    int32 cursor_                 = 0;
    int32 top_voxel_              = 0;
    uint64 edits_                 = 0;
    bool started_                 = false;
    bool build_known_air_         = false;
    bool target_ready_            = false;
    bool build_failed_            = false;
    bool build_arming_            = false;
    uint64 build_failures_        = 0;
    uint64 initial_target_chunks_ = 0;

    uint64 mesh_base_ = 0;
};

}  // namespace vw::testbed
