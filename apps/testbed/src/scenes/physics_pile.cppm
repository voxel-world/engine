export module vw.testbed:scenes.physics_pile;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

// см. docs/optimization.md#c7-физика-под-нагрузкой
class physics_pile_scene final : public scene {
public:
    physics_pile_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "physics-pile";
    }

    auto tick(float32 delta_time) -> void override;

    [[nodiscard]] auto default_camera() const -> camera_hint override {
        return {.offset = {0.0f, 110.0f, 300.0f}, .pitch = -20.0f, .yaw = 180.0f};
    }

    [[nodiscard]] auto is_ready() const -> bool override;

    auto collect_report(gfx::report& out) const -> void override;
    auto ui() -> void override;

private:
    struct thing_shape final {
        std::string_view model;
        vec3i size;
        voxel fill;
        float32 mass;
    };

    static constexpr std::array<thing_shape, 3> shapes{{
        {.model = "pile_small", .size = {6, 6, 6}, .fill = voxels::brown[4], .mass = 1.0f},
        {.model = "pile_crate", .size = {10, 8, 12}, .fill = voxels::gray[9], .mass = 2.0f},
        {.model = "pile_chest", .size = {16, 10, 16}, .fill = voxels::green[8], .mass = 5.0f},
    }};

    static constexpr float32 thing_spacing   = 20.0f;
    static constexpr float32 layer_rise      = 22.0f;
    static constexpr float32 drop_lift       = 40.0f;
    static constexpr uint32 layers           = 4;
    static constexpr float32 toss_speed      = 260.0f;
    static constexpr float32 toss_lean       = 40.0f;
    static constexpr uint32 toss_round       = 90;
    static constexpr float32 walker_speed    = 60.0f;
    static constexpr float32 walker_pull     = 2.0f;
    static constexpr vec3f walker_extents{10.0f, 27.0f, 10.0f};
    static constexpr float32 arm_swing       = 0.15f;
    static constexpr float32 fountain_rise   = 90.0f;
    static constexpr float32 fountain_spread = 120.0f;
    static constexpr uint32 particles_a_frame = 100;
    static constexpr float32 frames_a_second = 60.0f;
    static constexpr float32 settled_share   = 0.9f;
    static constexpr uint32 most_settle_frames = 1800;

    struct walker final {
        ecs::entity ent;
        std::size_t pile = 0;
        float32 phase    = 0.0f;
    };

    [[nodiscard]] auto pile_xz_(std::size_t pile) const -> vec2f;
    [[nodiscard]] auto pile_radius_() const -> float32;
    [[nodiscard]] auto surface_at_(const vec2f& at) const -> std::optional<float32>;
    [[nodiscard]] auto spawn_piles_() -> bool;
    auto spawn_thing_(std::size_t pile, uint32 index, const vec2f& at, float32 height) -> void;
    auto spawn_walker_(std::size_t pile, uint32 index, float32 height) -> void;
    auto toss_() -> void;
    auto walk_() -> void;
    auto spray_() -> void;
    [[nodiscard]] auto settled_count_() const -> uint32;
    [[nodiscard]] auto has_settled_() const -> bool;

    uint32 things_asked_    = 100;
    uint32 tossed_asked_    = 10;
    uint32 walkers_asked_   = 10;
    uint32 particles_asked_ = 0;
    bool standing_          = false;

    std::array<std::shared_ptr<asset::model>, shapes.size()> models_{};
    std::vector<std::vector<ecs::entity>> things_;
    std::vector<walker> walkers_;
    std::vector<float32> grounds_;
    std::optional<ecs::particle_kind> spark_;
    bool spawned_         = false;
    uint32 frame_         = 0;
    uint32 spawned_frame_ = 0;
    uint32 sprayed_       = 0;
    bool walking_         = false;
    uint64 counted_frames_ = 0;
    uint64 awake_sum_      = 0;
    uint64 contacts_sum_   = 0;
    uint64 swept_sum_      = 0;
};

}  // namespace vw::testbed
