export module vw.game:humanoid.body;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :input.mapper;
import :effects;

// см. docs/ENGINE.md#слои-бойца
export namespace vw::game {

class humanoid_system;
class humanoid_reaction_system;

inline constexpr std::string_view humanoid_prefab = "p_humanoid";

inline constexpr std::size_t humanoid_locomotion_layer = 0;
inline constexpr std::size_t humanoid_action_layer     = 1;
inline constexpr std::size_t humanoid_reaction_layer   = 2;
inline constexpr std::string_view humanoid_flinch_clip = "animations/a_humanoid_flinch.voxa";

enum class air_state : uint8 {
    ground,
    rising,
    falling,
};

enum class stagger_kind : uint8 {
    hit,
    guard_break,
    parried,
};

enum class blow_kind : uint8 {
    none,
    flinch,
    stagger,
    death,
};

struct reaction_tuning final {
    float32 stagger_memory_seconds   = 5.0f;
    float32 stagger_immunity_seconds = 1.0f;
};

struct humanoid_tuning final {
    float32 run_turn_degrees_per_second    = 360.0f;
    float32 attack_turn_degrees_per_second = 800.0f;
    float32 acceleration_seconds           = 0.15f;
    float32 deceleration_seconds           = 0.2f;
    float32 lean_forward_degrees           = 5.0f;
    float32 lean_back_degrees              = 4.0f;
    float32 lean_side_degrees              = 8.0f;
    float32 lean_follow_seconds            = 0.08f;
    float32 head_turn_degrees              = 35.0f;
    float32 head_follow_seconds            = 0.12f;
    float32 watch_turn_degrees             = 45.0f;
    float32 watch_settle_degrees           = 5.0f;
    float32 watch_turn_degrees_per_second  = 180.0f;
    float32 input_buffer_seconds           = 0.15f;
    float32 coyote_seconds                 = 0.1f;
    float32 step_hop_voxels                = 1.0f;
    float32 model_sink_seconds             = 0.12f;
    float32 model_air_sink_seconds         = 0.03f;
    float32 model_lift_limit               = 16.0f;
    float32 ride_lead_voxels               = 1.0f;
    float32 ride_rise_speed                = 250.0f;
    float32 ride_sink_speed                = 200.0f;
    float32 fall_after_seconds             = 0.1f;
    float32 jump_impulse                   = 150.0f;
    float32 hard_landing_voxels            = 2.0f;
    float32 stride_voxels                  = 5.0f;
    float32 stride_lead_pitch_degrees      = 15.0f;
    float32 stride_trail_pitch_degrees     = 25.0f;
    float32 stride_arm_swing_voxels        = 3.0f;
    float32 stride_follow_seconds          = 0.1f;
    float32 guard_speed_scale              = 0.5f;
    float32 guard_back_speed_scale         = 0.35f;
    float32 guard_side_speed_scale         = 0.35f;
    float32 guard_turn_degrees_per_second  = 720.0f;
    float32 stance_step_speed              = 40.0f;
    float32 run_step_speed                 = 100.0f;
    float32 sprint_pace                    = 1.5f;
    float32 sprint_acceleration_seconds    = 0.3f;
    float32 sprint_lean_degrees            = 6.0f;
    float32 stance_turn_step_degrees       = 35.0f;
    float32 stance_turn_follow_degrees     = 10.0f;
    float32 stance_turn_step_seconds       = 0.15f;
    float32 stance_turn_step_lift          = 1.5f;
};

[[nodiscard]] auto stance_pace(
    const humanoid_tuning& tuning, const vec3f& move_dir, const vec3f& forward, const vec3f& right
) -> float32;

auto age_input_buffer(float32& seconds_left, float32 delta_time) -> void;

[[nodiscard]] auto turned(const quat& turn, const vec3f& v) -> vec3f;

enum class drive_rank : uint8 {
    swing,
    rush,
    dodge,
};

struct body_drive final {
    vec3f move_input{0.0f, 0.0f, 0.0f};
    float32 acceleration_seconds    = 0.0f;
    float32 deceleration_seconds    = 0.0f;
    float32 turn_degrees_per_second = 0.0f;
    std::optional<vec3f> facing;
    drive_rank rank = drive_rank::swing;
};

// см. docs/ENGINE.md#заказы-телу
struct body_orders_component final {
    auto offer_drive(const body_drive& wanted) -> void {
        if (!drive || drive->rank <= wanted.rank) {
            drive = wanted;
        }
    }

    [[nodiscard]] auto held_by_other(std::string_view by) const -> bool {
        return !action_claim.empty() && action_claim != by;
    }

    auto claim(std::string_view by, bool busy) -> void {
        if (busy && action_claim.empty()) {
            action_claim = by;
        } else if (!busy && action_claim == by) {
            action_claim = {};
        }
    }

    bool stance    = false;
    bool unslowed  = false;
    bool striking  = false;
    bool committed = false;
    bool busy      = false;
    std::optional<body_drive> drive;
    float32 spin_radians = 0.0f;
    std::optional<quat> tumble;
    vec3f tumble_offset{0.0f, 0.0f, 0.0f};
    float32 lift = 0.0f;
    std::string_view action_claim;
};

struct control_heading final {
    vec3f forward{0.0f, 0.0f, 1.0f};
    vec3f right{1.0f, 0.0f, 0.0f};
    vec3f move_dir{0.0f, 0.0f, 0.0f};
    float32 pace = 1.0f;
    bool moving  = false;
};

struct humanoid_rig_component final {
    humanoid_rig_component() = default;
    humanoid_rig_component(ecs::entity pose, const std::array<ecs::entity, 6>& parts)
        : pose_{pose}, parts_{parts} {}

    [[nodiscard]] auto get_pose() const -> ecs::entity {
        return pose_;
    }

    [[nodiscard]] auto get_body() const -> ecs::entity {
        return parts_[0];
    }

    [[nodiscard]] auto get_head() const -> ecs::entity {
        return parts_[1];
    }

    [[nodiscard]] auto get_hand_right() const -> ecs::entity {
        return parts_[2];
    }

    [[nodiscard]] auto get_hand_left() const -> ecs::entity {
        return parts_[3];
    }

    [[nodiscard]] auto get_foot_right() const -> ecs::entity {
        return parts_[4];
    }

    [[nodiscard]] auto get_foot_left() const -> ecs::entity {
        return parts_[5];
    }

    [[nodiscard]] auto get_parts() const -> const std::array<ecs::entity, 6>& {
        return parts_;
    }

private:
    ecs::entity pose_;
    std::array<ecs::entity, 6> parts_{};
};

struct body_status_component final {
    [[nodiscard]] auto is_struck() const -> bool {
        return struck_;
    }

    [[nodiscard]] auto is_dead() const -> bool {
        return dead_;
    }

    [[nodiscard]] auto get_stagger_tier() const -> uint32 {
        return stagger_tier_;
    }

    [[nodiscard]] auto is_stagger_immune() const -> bool {
        return stagger_immunity_left_ > 0.0f;
    }

    [[nodiscard]] auto is_frozen() const -> bool {
        return frozen_;
    }

    [[nodiscard]] auto get_freeze_seconds_left() const -> float32 {
        return freeze_left_;
    }

    [[nodiscard]] auto get_staggers() const -> uint32 {
        return staggers_;
    }

    [[nodiscard]] auto get_flinches() const -> uint32 {
        return flinches_;
    }

    [[nodiscard]] auto is_body_locked() const -> bool {
        return body_locked_;
    }

private:
    friend class humanoid_reaction_system;

    float32 body_locked_seconds_   = 0.0f;
    float32 freeze_left_           = 0.0f;
    float32 stagger_memory_left_   = 0.0f;
    float32 stagger_immunity_left_ = 0.0f;
    uint32 stagger_tier_           = 0;
    uint32 staggers_               = 0;
    uint32 flinches_               = 0;
    blow_kind blow_                = blow_kind::none;
    stagger_kind stagger_          = stagger_kind::hit;
    bool body_locked_              = false;
    bool struck_                   = false;
    bool dead_                     = false;
    bool frozen_                   = false;
    bool freeze_fresh_             = false;
};

struct locomotion_component final {
    [[nodiscard]] auto is_sprinting() const -> bool {
        return sprinting_;
    }

    [[nodiscard]] auto is_in_stance() const -> bool {
        return in_stance_;
    }

    [[nodiscard]] auto is_braced() const -> bool {
        return braced_;
    }

    [[nodiscard]] auto is_attacking() const -> bool {
        return attacking_;
    }

    [[nodiscard]] auto is_committed() const -> bool {
        return committed_;
    }

    [[nodiscard]] auto get_air_state() const -> air_state {
        return air_state_;
    }

    [[nodiscard]] auto has_leapt() const -> bool {
        return leapt_;
    }

    [[nodiscard]] auto get_soft_landings() const -> uint32 {
        return soft_landings_;
    }

    [[nodiscard]] auto get_hard_landings() const -> uint32 {
        return hard_landings_;
    }

private:
    friend class humanoid_system;

    float32 burden_pace_   = 1.0f;
    float32 jump_buffered_ = -1.0f;
    uint32 seen_jump_count_ = 0;
    air_state air_state_   = air_state::ground;
    float32 ground_height_ = 0.0f;
    float32 air_top_       = 0.0f;
    uint32 soft_landings_  = 0;
    uint32 hard_landings_  = 0;
    bool air_from_jump_    = false;
    bool leapt_            = false;
    bool watchful_         = false;
    bool watch_turning_    = false;
    bool in_stance_        = false;
    bool sprinting_        = false;
    bool sprint_spent_     = false;
    bool braced_           = false;
    bool attacking_        = false;
    bool committed_        = false;
};

struct body_pose_component final {
    struct planted_foot {
        float32 plant_yaw    = 0.0f;
        float32 twist        = 0.0f;
        float32 step_from    = 0.0f;
        float32 step_elapsed = -1.0f;
        float32 lift         = 0.0f;
        vec3f turn_offset{0.0f, 0.0f, 0.0f};
        vec3f anchor{0.0f, 0.0f, 0.0f};
    };

    [[nodiscard]] auto foot_twist_degrees(std::size_t foot) const -> float32 {
        return math::degrees(feet[foot].twist);
    }

    [[nodiscard]] auto is_foot_stepping(std::size_t foot) const -> bool {
        return feet[foot].step_elapsed >= 0.0f;
    }

    vec3f previous_planar_velocity{0.0f, 0.0f, 0.0f};
    float32 lean_forward_degrees = 0.0f;
    float32 lean_right_degrees   = 0.0f;
    float32 head_yaw_degrees     = 0.0f;
    float32 stride               = 0.0f;
    std::array<planted_foot, 2> feet{};
    uint32 turn_steps     = 0;
    bool pushed_with_left = true;
};

[[nodiscard]] auto heading_of(const input_frame& frame) -> control_heading;

class humanoid_reaction_system final {
public:
    static constexpr std::string_view system_name = "humanoid_reaction";

    humanoid_reaction_system(ecs::world& w, asset::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    auto stagger(
        ecs::entity fighter, float32 stun_seconds = 0.0f, stagger_kind kind = stagger_kind::hit
    ) -> bool;
    auto flinch(ecs::entity fighter) -> bool;
    auto die(ecs::entity fighter) -> bool;
    auto revive(ecs::entity fighter) -> bool;
    auto freeze(ecs::entity fighter, float32 seconds) -> void;

    [[nodiscard]] auto tuning() -> reaction_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    asset::asset_storage* assets_;
    reaction_tuning tuning_;
};

class body_orders_system final {
public:
    static constexpr std::string_view system_name = "body_orders";

    explicit body_orders_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

private:
    ecs::world* world_;
};

class humanoid_system final {
public:
    static constexpr std::string_view system_name = "humanoid";

    humanoid_system(ecs::world& w, asset::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto spawn(std::string_view body_prefab = humanoid_prefab) -> ecs::entity;
    auto wear(ecs::entity fighter, std::string_view body_prefab) -> bool;

    // см. docs/ENGINE.md#толпа
    auto keep_watch(ecs::entity fighter, bool watchful) -> void;

    [[nodiscard]] auto tuning() -> humanoid_tuning& {
        return tuning_;
    }

    auto burden(ecs::entity fighter, float32 pace_share) -> void;

private:
    [[nodiscard]] auto create_body_part_(
        ecs::entity parent, std::string_view body_prefab, std::string_view part_name
    ) const -> ecs::entity;
    auto attach_machines_(ecs::entity root, std::string_view body_prefab) const -> void;
    auto lean_(ecs::entity ent, const locomotion_component& moving, float32 delta_time) const -> void;
    auto swing_legs_(ecs::entity ent, const locomotion_component& moving, float32 delta_time) const -> void;
    auto plant_feet_(ecs::entity ent, const locomotion_component& moving, float32 delta_time) const -> void;
    auto turn_head_(ecs::entity ent, const vec3f& look, float32 delta_time) const -> void;
    auto pace_steps_(ecs::entity ent) const -> void;

    ecs::world* world_;
    asset::asset_storage* assets_;
    humanoid_tuning tuning_;
};

}  // namespace vw::game
