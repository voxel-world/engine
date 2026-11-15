export module vw.testbed:scenes.visual_bounds;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

class visual_bounds_scene final : public scene {
public:
    visual_bounds_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "visual-bounds";
    }

    [[nodiscard]] auto default_camera() const -> camera_hint override {
        return {.offset = {0.0F, 0.0F, 260.0F}, .pitch = -10.0F, .yaw = 180.0F};
    }

    auto on_world_ready() -> void override;
    auto tick(float32 delta_time) -> void override;
    auto collect_report(gfx::report& out) const -> void override;

private:
    auto tick_grid_probe_() -> void;

    std::array<ecs::entity, 2> bars_;
    std::shared_ptr<vw::content::chunk_volume> probe_volume_;
    vw::content::model_identity probe_identity_;
    std::array<uint32, 5> probe_volumes_{};
    uint32 probe_checks_           = 0;
    uint32 probe_errors_           = 0;
    bool grid_binding_probe_       = false;
    bool probe_identity_unchanged_ = true;
    float32 seconds_               = 0.0F;
    std::optional<float32> fixed_angle_;
    uint32 frames_         = 0;
    bool clear_model_      = false;
    bool remove_transform_ = false;
    bool empty_model_      = false;
    bool remove_models_    = false;
    bool spawned_          = false;
};

}  // namespace vw::testbed
