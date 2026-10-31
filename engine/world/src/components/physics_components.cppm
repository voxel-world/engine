export module vw.world:components.physics;

import std;

import vw.core;
import vw.ecs;
import vw.physics;
import :spatial;

export namespace vw::ecs {

class animation_fsm_system;
class animation_system;
class hierarchy_system;
class light_system;
class model_system;
class physics_system;
class socket_system;
class spatial_system;
class transform_system;
class world_grid_system;

// см. docs/architecture/physics.md#физика
struct rigid_body_component final {
    float32 mass          = 1.0F;
    bool shoving          = true;
    vec3f velocity{0.0F, 0.0F, 0.0F};
    vec3f impulse{0.0F, 0.0F, 0.0F};
    float32 gravity_scale = 1.0F;
    float32 drag          = 5.0F;
    // см. docs/architecture/world.md#мировая-сетка
    float32 ground_friction = 0.0F;
};

struct rigid_body_state_component final {
    using written_by = physics_system;

    bool grounded = false;
    bool frozen   = false;
    vec3f stepped_from{0.0F, 0.0F, 0.0F};
    vec3f stepped_to{0.0F, 0.0F, 0.0F};
    physics::ride_probe ride_probe{};
};

// см. docs/architecture/physics.md#физика
struct loose_body_component final {
    float32 mass = 1.0F;
    vec3f spin{0.0F, 0.0F, 0.0F};
};

struct loose_body_state_component final {
    using written_by = physics_system;

    vec3f written_velocity{0.0F, 0.0F, 0.0F};
    vec3f written_spin{0.0F, 0.0F, 0.0F};
    bool asleep = false;
};

using axis_flags = uint8;

namespace axis_flag {
inline constexpr axis_flags none = 0;
inline constexpr axis_flags x    = 1;
inline constexpr axis_flags y    = 2;
inline constexpr axis_flags z    = 4;
inline constexpr axis_flags xz   = x | z;
inline constexpr axis_flags xyz  = x | y | z;
}  // namespace axis_flag

struct movement_intent_component final {
    vec3f wish_velocity{0.0F, 0.0F, 0.0F};
    axis_flags wish_axes = axis_flag::xz;
};

// см. docs/architecture/game-combat.md#игра-и-бой
inline auto wish_planar(
    movement_intent_component& intent, const vec3f& planar
) -> void {
    intent.wish_velocity.x = planar.x;
    intent.wish_velocity.z = planar.z;
    intent.wish_axes       = static_cast<axis_flags>(axis_flag::xz | (intent.wish_axes & axis_flag::y));
}

inline auto launch(
    movement_intent_component& intent, float32 vertical_speed
) -> void {
    intent.wish_velocity.y = vertical_speed;
    intent.wish_axes       = axis_flag::xz | axis_flag::y;
}

// см. docs/architecture/physics.md#физика
struct walker_gait_component final {
    physics::walker_gait gait{
        .leg_voxels      = 1.0F,
        .step_hop_voxels = 0.0F,
        .rise_speed      = 250.0F,
        .sink_speed      = 200.0F,
        .move_speed      = 100.0F,
        .lead_voxels     = 1.0F,
    };
};

}  // namespace vw::ecs
