export module vw.testbed:scenes.particle_storm;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

// см. docs/rendering.md#частицы
class particle_storm_scene final : public scene {
public:
    particle_storm_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "particle-storm";
    }

    auto tick(float32 delta_time) -> void override;

    [[nodiscard]] auto default_camera() const -> camera_hint override {
        return {.rig = "spin", .pitch = -25.0f, .degrees_per_frame = 0.0625f};
    }

    [[nodiscard]] auto is_ready() const -> bool override;

    auto ui() -> void override;

private:
    static constexpr float32 fountain_rise   = 120.0f;
    static constexpr float32 fountain_spread = 160.0f;
    static constexpr float32 frames_a_second = 60.0f;
    static constexpr int32 crates            = 16;
    static constexpr float32 crate_ring      = 120.0f;
    static constexpr float32 crate_side      = 24.0f;

    int32 alive_asked_     = 8000;
    int32 per_frame_asked_ = 100;
    bool meets_bodies_     = false;

    std::optional<float32> ground_;
    std::optional<ecs::particle_kind> debris_;
    uint32 spawned_ = 0;
};

}  // namespace vw::testbed
