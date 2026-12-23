export module vw.testbed:scenes.torches;

import std;

import vw.core;
import vw.world;
import vw.world.content;
import vw.gfx;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

enum class torch_layout : uint8 {
    room,
    street,
    crowd,
};

class torch_scene : public scene {
public:
    torch_scene(testbed_app& stand, const arg_reader& args, torch_layout layout);

    [[nodiscard]] auto name() const -> std::string_view override;
    [[nodiscard]] auto default_camera() const -> camera_hint override;
    [[nodiscard]] auto is_ready() const -> bool override;

    auto on_world_ready() -> void override;
    auto tick(float32 delta_time) -> void override;
    auto collect_report(gfx::report& out) const -> void override;
    auto ui() -> void override;

    static constexpr int32 room_half_z    = 10;
    static constexpr int32 room_low_x     = -14;
    static constexpr int32 wall_x         = 11;
    static constexpr int32 chamber_high_x = 22;
    static constexpr int32 room_height    = 10;
    static constexpr int32 rock_above     = 12;
    static constexpr uint32 door_period   = 240;
    static constexpr int32 street_spacing = 12;
    static constexpr int32 street_columns = 8;
    static constexpr int32 crowd_radius   = 10;
    static constexpr uint32 crowd_sparse  = 32;
    static constexpr float32 crowd_gap    = 1.5F;
    static constexpr float32 torch_range  = 16.0F;
    static constexpr float32 lava_range   = 12.0F;

private:
    struct walker {
        ecs::entity body;
        float32 phase  = 0.0F;
        float32 radius = 0.0F;
    };

    auto publish_models_() -> void;
    [[nodiscard]] auto build_room_() -> bool;
    [[nodiscard]] auto build_street_() -> bool;
    [[nodiscard]] auto build_crowd_() -> bool;
    [[nodiscard]] auto build_slope_() -> bool;
    auto place_torch_on_post_(vec3i foot, vec2f within = {0.3F, 0.3F}) -> void;
    auto place_bare_torch_(vec3i foot, vec2f within = {0.5F, 0.5F}) -> ecs::entity;
    [[nodiscard]] static auto crowd_place_(uint32 index, uint32 count) -> vec2f;
    auto drift_flank_() -> void;
    auto build_flank_() -> bool;
    [[nodiscard]] auto flank_foot_(uint32 index) const -> vec3i;
    [[nodiscard]] auto build_sides_() -> bool;
    auto drift_sides_() -> void;
    [[nodiscard]] auto sides_pose_() const -> camera_hint;
    auto place_hero_(vec3i foot) -> ecs::entity;
    auto place_brazier_(vec3i foot) -> void;
    auto place_lantern_(vec3i at) -> ecs::entity;
    auto set_door_(bool shut) -> void;
    auto swing_arm_() -> void;
    auto move_walkers_() -> void;
    auto walk_camera_() -> void;
    auto swing_camera_() -> void;
    [[nodiscard]] auto slope_pose_() const -> camera_hint;

    [[nodiscard]] auto is_flank_() const -> bool;
    [[nodiscard]] auto world_at_(vec3f voxels) const -> vec3f;
    [[nodiscard]] auto torch_light_(bool reserved) const -> ecs::light_component;

    torch_layout layout_;
    std::string view_;
    uint32 torches_wanted_ = 64;
    uint32 bodies_wanted_  = 8;
    bool walk_             = false;
    bool bare_             = false;
    int32 field_spacing_   = 0;
    bool door_cycles_      = true;

    std::optional<camera_hint> framing_;
    float32 slope_turn_ = 0.1F;
    vec3f slope_torch_{};
    vec3f walk_from_{};
    float32 walk_yaw_ = 0.0F;

    vw::content::model torch_model_;
    vw::content::model post_model_;
    vw::content::model brazier_model_;
    vw::content::model body_model_;
    vw::content::model arm_model_;

    ecs::entity arm_ = ecs::invalid_entity;
    std::vector<walker> walkers_;

    struct drifter {
        ecs::entity light;
        vec3f home;
        bool side = false;
    };

    std::vector<drifter> drifters_;
    struct stander {
        ecs::entity body;
        vec3f home;
        float32 phase = 0.0F;
    };
    std::vector<stander> standers_;
    int32 station_ = -1;
    bool pillars_  = false;
    std::string lit_floor_;
    bool torch_posts_    = false;
    bool torch_blocks_   = false;
    uint32 fire_blocks_  = 0;
    float32 drift_       = 0.0F;
    float32 pan_         = 0.0F;
    uint32 drift_frames_ = 0;
    vec3i door_low_{};
    vec3i door_high_{};
    bool door_shut_ = false;

    bool built_      = false;
    bool failed_     = false;
    int32 floor_     = 0;
    uint32 frames_   = 0;
    uint32 torches_  = 0;
    uint32 lanterns_ = 0;
    uint32 braziers_ = 0;
    uint64 voxels_   = 0;
};

class torch_room_scene final : public torch_scene {
public:
    torch_room_scene(
        testbed_app& stand, const arg_reader& args
    )
        : torch_scene{stand, args, torch_layout::room} {}
};

class torch_street_scene final : public torch_scene {
public:
    torch_street_scene(
        testbed_app& stand, const arg_reader& args
    )
        : torch_scene{stand, args, torch_layout::street} {}
};

class torch_crowd_scene final : public torch_scene {
public:
    torch_crowd_scene(
        testbed_app& stand, const arg_reader& args
    )
        : torch_scene{stand, args, torch_layout::crowd} {}
};

}  // namespace vw::testbed
