export module vw.physics:solver;

import std;

import vw.core;
import :geometry;
import :voxels;
import :contact;
import :space;

// см. docs/physics-plan.md#3-решатель-без-вращения
export namespace vw::physics {

struct solver_tuning final {
    uint32 least_iterations    = 8;
    uint32 most_iterations     = 16;
    float32 iterations_per_doubling = 1.0f;
    uint32 shock_iterations    = 2;
    uint32 position_iterations = 4;
    float32 contact_margin     = 0.5f;
    float32 allowed_depth      = 0.05f;
    float32 depth_correction   = 0.1f;
    float32 most_correction_speed = 20.0f;
    float32 sleep_speed        = 4.0f;
    float32 sleep_seconds      = 0.5f;
    float32 sleep_depth        = 0.25f;
    float32 wake_speed         = 15.0f;
    float32 support_slope      = 0.7f;
    float32 most_mass_ratio    = 4.0f;
    float32 spin_damping       = 0.5f;
    float32 lookahead_reach    = 64.0f;
    float32 sweep_share        = 0.5f;
    float32 most_rise_speed    = 25.0f;
    float32 most_spin          = 12.0f;
    float32 squeeze_alignment  = 0.5f;
    uint32 crowd_iterations    = 4;
    float32 crowd_slop         = 0.01f;
};

struct solver_report final {
    uint32 awake    = 0;
    uint32 asleep   = 0;
    uint32 frozen   = 0;
    uint32 contacts = 0;
    uint32 unloaded = 0;
    uint32 swept    = 0;
    uint32 woken    = 0;
};

class solver final {
public:
    auto step(space& bodies, const voxel_field* voxels, float32 delta_seconds, const vec3f& gravity) -> void;
    auto part_walkers(space& bodies, const voxel_field* voxels) -> void;

    [[nodiscard]] auto tuning() -> solver_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto report() const -> const solver_report& {
        return report_;
    }

private:
    struct row_lever final {
        vec3f lever_a{0.0f, 0.0f, 0.0f};
        vec3f lever_b{0.0f, 0.0f, 0.0f};
        vec3f turn_a{0.0f, 0.0f, 0.0f};
        vec3f turn_b{0.0f, 0.0f, 0.0f};
    };

    struct contact_row final {
        uint32 a = 0;
        uint32 b = body_id::no_index;
        vec3f normal{0.0f, 1.0f, 0.0f};
        vec3f first_tangent{1.0f, 0.0f, 0.0f};
        vec3f second_tangent{0.0f, 0.0f, 1.0f};
        vec3f arm_a{0.0f, 0.0f, 0.0f};
        vec3f arm_b{0.0f, 0.0f, 0.0f};
        vec3f carried_velocity{0.0f, 0.0f, 0.0f};
        float32 depth         = 0.0f;
        float32 inverse_a     = 0.0f;
        float32 inverse_b     = 0.0f;
        float32 turning_a     = 1.0f;
        float32 turning_b     = 1.0f;
        float32 normal_mass   = 0.0f;
        float32 first_mass    = 0.0f;
        float32 second_mass   = 0.0f;
        float32 target_speed  = 0.0f;
        float32 friction      = 0.0f;
        float32 pushed        = 0.0f;
        float32 first_rubbed  = 0.0f;
        float32 second_rubbed = 0.0f;
        float32 corrected     = 0.0f;
        uint64 key            = 0;
        uint8 rank            = 0;
        uint8 lower           = 0;
        uint32 island         = 0;
        uint32 floor_level    = 0;
        float32 shock_normal_mass = 0.0f;
        float32 shock_first_mass  = 0.0f;
        float32 shock_second_mass = 0.0f;
        bool driven           = false;
        std::array<row_lever, 3> levers{};
    };

    struct carried_impulse final {
        float32 pushed = 0.0f;
        vec3f rubbed{0.0f, 0.0f, 0.0f};
    };

    struct carried_slot final {
        uint64 key = 0;
        carried_impulse impulse;
    };

    struct solver_motion final {
        vec3f velocity{0.0f, 0.0f, 0.0f};
        vec3f spin{0.0f, 0.0f, 0.0f};
    };

    struct sleeping_touch final {
        uint32 toucher = 0;
        body_id sleeper;
        bool shaken = false;
    };

    struct body_frame final {
        vec3f inverse_inertia{0.0f, 0.0f, 0.0f};
        std::array<vec3f, 3> axes{};
    };

    [[nodiscard]] auto turned_impulse_(uint32 body, float32 scale, const vec3f& torque) const -> vec3f;
    [[nodiscard]] auto row_mass_(const contact_row& row, const vec3f& direction) const -> float32;
    [[nodiscard]] auto lever_of_(const contact_row& row, const vec3f& direction) const -> row_lever;
    [[nodiscard]] auto lever_mass_(const contact_row& row, std::size_t axis) const -> float32;
    [[nodiscard]] auto closing_(const contact_row& row, std::size_t axis, const vec3f& direction) const -> float32;
    auto push_along_(const contact_row& row, std::size_t axis, const vec3f& direction, float32 amount) -> void;
    auto push_(const contact_row& row, const vec3f& impulse) -> void;
    [[nodiscard]] auto relative_velocity_(const contact_row& row) const -> vec3f;
    [[nodiscard]] auto carried_of_(uint64 key) const -> const carried_impulse*;
    auto keep_carried_() -> void;
    auto gather_rows_(space& bodies, const voxel_field* voxels, float32 delta_seconds) -> void;
    auto group_islands_() -> void;
    auto lay_levels_() -> void;
    auto solve_row_(contact_row& row) -> void;
    auto solve_on_lower_(contact_row& row) -> void;
    auto push_upper_along_(const contact_row& row, std::size_t axis, const vec3f& direction, float32 amount) -> void;
    [[nodiscard]] auto upper_mass_(const contact_row& row, std::size_t axis) const -> float32;
    auto solve_velocities_() -> void;
    auto solve_depths_(float32 delta_seconds) -> void;
    auto cap_contact_gains_(space& bodies) -> void;
    auto settle_(space& bodies, float32 delta_seconds) -> void;
    auto move_(space& bodies, const voxel_field* voxels, float32 delta_seconds) -> void;
    [[nodiscard]] auto root_(uint32 index) -> uint32;

    solver_tuning tuning_;
    solver_report report_;
    std::vector<uint32> awake_;
    std::vector<contact_row> rows_;
    std::vector<contact_row> sorted_rows_;
    std::vector<uint32> island_ordinal_;
    std::vector<uint32> sort_counts_;
    std::vector<uint64> shock_keys_;
    std::vector<solver_motion> motions_;
    std::vector<body_contact> touching_;
    std::vector<body_id> nearby_;
    std::vector<body_frame> frames_;
    std::vector<vec3f> pseudo_;
    std::vector<vec3f> pseudo_spin_;
    std::vector<vec3f> before_;
    std::vector<vec3f> before_spin_;
    std::vector<uint32> parent_;
    std::vector<uint8> moving_;
    std::vector<uint8> held_;
    std::vector<sleeping_touch> sleeping_touches_;
    std::vector<uint32> island_size_;
    std::vector<uint32> level_;
    std::vector<uint32> shock_order_;
    std::vector<uint32> walkers_;
    std::vector<uint8> pinned_;
    std::vector<carried_slot> carried_;
    std::vector<carried_slot> next_carried_;
};

}  // namespace vw::physics
