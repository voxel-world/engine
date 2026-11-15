export module vw.testbed:scenes.model_dormancy;

import std;
import vw.core;
import vw.gfx;
import vw.asset;
import vw.ecs;
import vw.world;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

class model_dormancy_scene final : public scene {
public:
    model_dormancy_scene(testbed_app& stand, const arg_reader& args);
    [[nodiscard]] auto name() const -> std::string_view override {
        return "model-dormancy";
    }
    auto update(float32 delta_time) -> void override;
    [[nodiscard]] auto default_camera() const -> camera_hint override {
        return framing_.value_or(camera_hint{});
    }
    [[nodiscard]] auto is_ready() const -> bool override {
        return complete_;
    }
    auto collect_report(gfx::report& out) const -> void override;

private:
    struct group final {
        ecs::entity root;
        ecs::entity part;
        asset::model_ref reference;
        vec3f initial_position;
    };
    auto spawn_() -> void;
    auto transition_(bool restore) -> void;
    auto drive_parts_() -> void;

    std::string phase_;
    uint32 count_;
    bool loose_;
    bool driven_;
    std::vector<group> groups_;
    std::optional<camera_hint> framing_;
    uint32 frame_          = 0;
    uint32 parked_         = 0;
    uint32 restored_       = 0;
    uint32 errors_         = 0;
    float64 park_us_       = 0.0;
    float64 restore_us_    = 0.0;
    float32 cycle_seconds_ = 0.0F;
    bool seeded_           = false;
    bool dormant_          = false;
    bool complete_         = false;
};

}  // namespace vw::testbed
