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

// см. docs/architecture/render-frame.md#кадр-и-вывод-изображения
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

    auto collect_report(gfx::report& out) const -> void override;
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
    int32 storms_          = 1;
    float32 storm_spacing_ = 1024.0f;

    [[nodiscard]] auto storm_xz_(int32 storm) const -> vec2f;
    [[nodiscard]] auto surface_at_(const vec2f& at) const -> std::optional<float32>;
    [[nodiscard]] auto settle_grounds_() -> bool;
    auto seat_crate_(const vec3f& foot) -> void;

    std::vector<float32> grounds_;
    std::vector<vec3f> crate_feet_;
    bool ground_ = false;
    std::optional<ecs::particle_kind> debris_;
    uint32 spawned_ = 0;
};

}  // namespace vw::testbed
