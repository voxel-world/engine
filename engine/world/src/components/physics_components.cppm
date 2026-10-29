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

struct rigid_body_component final {
    [[nodiscard]] auto get_model_lift() const -> float32 {
        return model_lift_;
    }

    [[nodiscard]] auto get_ride_probe() const -> const physics::ride_probe& {
        return ride_probe_;
    }

    [[nodiscard]] auto get_velocity() const -> const vec3f& {
        return velocity_;
    }

    [[nodiscard]] auto get_impulse() const -> const vec3f& {
        return impulse_;
    }

    [[nodiscard]] auto get_gravity_scale() const -> float32 {
        return gravity_scale_;
    }

    [[nodiscard]] auto get_drag() const -> float32 {
        return drag_;
    }

    // см. docs/world.md#трение-об-опору
    [[nodiscard]] auto get_ground_friction() const -> float32 {
        return ground_friction_;
    }

    [[nodiscard]] auto is_grounded() const -> bool {
        return grounded_;
    }

    [[nodiscard]] auto is_frozen() const -> bool {
        return frozen_;
    }

    // см. docs/physics-plan.md#7-существа-в-решателе
    [[nodiscard]] auto get_mass() const -> float32 {
        return mass_;
    }

    [[nodiscard]] auto is_shoving() const -> bool {
        return shoving_;
    }

private:
    friend class physics_system;

    float32 mass_ = 1.0F;
    bool shoving_ = true;
    vec3f velocity_{0.0F, 0.0F, 0.0F};
    vec3f impulse_{0.0F, 0.0F, 0.0F};
    float32 gravity_scale_ = 1.0F;
    float32 drag_          = 5.0F;
    float32 ground_friction_ = 0.0F;
    bool grounded_         = false;
    bool frozen_           = false;
    vec3f stepped_from_{0.0F, 0.0F, 0.0F};
    vec3f stepped_to_{0.0F, 0.0F, 0.0F};
    physics::ride_probe ride_probe_{};
    float32 model_sink_seconds_     = 0.0F;
    float32 model_air_sink_seconds_ = 0.0F;
    float32 model_lift_limit_       = 0.0F;
    float32 model_height_           = 0.0F;
    float32 model_lift_             = 0.0F;
    bool model_height_known_        = false;
    entity model_node_{};
};

// см. docs/physics-plan.md#3-решатель-без-вращения
struct loose_body_component final {
    [[nodiscard]] auto get_mass() const -> float32 {
        return mass_;
    }

    [[nodiscard]] auto is_asleep() const -> bool {
        return asleep_;
    }

    [[nodiscard]] auto get_spin() const -> const vec3f& {
        return spin_;
    }

private:
    friend class physics_system;

    float32 mass_ = 1.0F;
    vec3f written_velocity_{0.0F, 0.0F, 0.0F};
    vec3f spin_{0.0F, 0.0F, 0.0F};
    vec3f written_spin_{0.0F, 0.0F, 0.0F};
    bool asleep_ = false;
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
    [[nodiscard]] auto get_wish_velocity() const -> const vec3f& {
        return wish_velocity_;
    }

    [[nodiscard]] auto get_wish_axes() const -> axis_flags {
        return wish_axes_;
    }

private:
    friend class physics_system;

    vec3f wish_velocity_{0.0F, 0.0F, 0.0F};
    axis_flags wish_axes_ = axis_flag::xz;
};

// см. docs/physics-plan.md#7-существа-в-решателе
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
