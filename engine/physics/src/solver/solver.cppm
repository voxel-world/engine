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
    uint32 velocity_iterations = 12;
    uint32 position_iterations = 4;
    float32 contact_margin     = 0.5f;
    float32 allowed_depth      = 0.05f;
    float32 depth_correction   = 0.2f;
    float32 bounce_speed       = 30.0f;
    float32 sleep_speed        = 4.0f;
    float32 sleep_seconds      = 0.5f;
    float32 sleep_depth        = 0.25f;
    float32 wake_speed         = 15.0f;
    float32 support_slope      = 0.7f;
    float32 slide_speed        = 40.0f;
    float32 least_support_share = 0.6f;
    float32 most_mass_ratio    = 10.0f;
};

struct solver_report final {
    uint32 awake     = 0;
    uint32 asleep    = 0;
    uint32 frozen    = 0;
    uint32 contacts  = 0;
    uint32 unloaded  = 0;
};

class solver final {
public:
    auto step(space& bodies, const voxel_field* voxels, float32 delta_seconds, const vec3f& gravity) -> void;

    [[nodiscard]] auto tuning() -> solver_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto report() const -> const solver_report& {
        return report_;
    }

private:
    struct contact_row final {
        uint32 a = 0;
        uint32 b = body_id::no_index;
        vec3f normal{0.0f, 1.0f, 0.0f};
        vec3f first_tangent{1.0f, 0.0f, 0.0f};
        vec3f second_tangent{0.0f, 0.0f, 1.0f};
        vec3f point{0.0f, 0.0f, 0.0f};
        vec3f carried_velocity{0.0f, 0.0f, 0.0f};
        float32 depth        = 0.0f;
        float32 inverse_a    = 0.0f;
        float32 inverse_b    = 0.0f;
        float32 mass         = 0.0f;
        float32 target_speed = 0.0f;
        float32 friction     = 0.0f;
        float32 pushed       = 0.0f;
        float32 first_rubbed = 0.0f;
        float32 second_rubbed = 0.0f;
        float32 corrected    = 0.0f;
        uint64 key           = 0;
        bool on_voxels       = false;
    };

    struct support_point final {
        uint32 body = 0;
        vec3f point{0.0f, 0.0f, 0.0f};
        bool on_voxels = false;
    };

    struct carried_impulse final {
        float32 pushed = 0.0f;
        vec3f rubbed{0.0f, 0.0f, 0.0f};
    };

    auto gather_rows_(space& bodies, const voxel_field* voxels, float32 delta_seconds) -> void;
    auto solve_velocities_(space& bodies) -> void;
    auto solve_depths_(float32 delta_seconds) -> void;
    auto keep_on_support_(space& bodies) -> void;
    auto settle_(space& bodies, float32 delta_seconds) -> void;
    [[nodiscard]] auto root_(uint32 index) -> uint32;

    solver_tuning tuning_;
    solver_report report_;
    std::vector<uint32> awake_;
    std::vector<contact_row> rows_;
    std::vector<body_contact> touching_;
    std::vector<body_id> nearby_;
    std::vector<vec3f> pseudo_;
    std::vector<uint32> parent_;
    std::vector<uint8> moving_;
    std::vector<uint8> held_;
    std::vector<float32> stillest_;
    std::vector<uint32> group_of_root_;
    std::vector<support_point> supports_;
    std::unordered_map<uint64, carried_impulse> carried_;
    std::unordered_map<uint64, carried_impulse> next_carried_;
    uint32 next_sleep_group_ = 1;
};

}  // namespace vw::physics
