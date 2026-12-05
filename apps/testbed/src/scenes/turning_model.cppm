export module vw.testbed:scenes.turning_model;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

class turning_model_scene final : public scene {
public:
    turning_model_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "turning-model";
    }

    auto tick(float32 delta_time) -> void override;

    [[nodiscard]] auto default_camera() const -> camera_hint override;

    [[nodiscard]] auto is_ready() const -> bool override {
        return placed_;
    }

    auto ui() -> void override;

private:
    static constexpr vec3i size{32, 40, 32};

    auto place_() -> void;
    auto turn_() -> void;
    [[nodiscard]] auto edge_degrees_() const -> float32;
    [[nodiscard]] auto swing_degrees_() const -> float32;

    float32 swing_degrees_most_ = 3.0f;
    float32 swing_frames_       = 600.0f;
    float32 offset_degrees_     = 0.0f;
    float32 camera_distance_    = 96.0f;
    bool still_camera_          = false;

    bool placed_   = false;
    uint32 frames_ = 0;
    vec3f base_{};
    ecs::entity body_{};
    vw::content::model model_;
};

}  // namespace vw::testbed
