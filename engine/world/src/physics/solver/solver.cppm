export module vw.world:physics.solver;

import std;

import vw.core;
import vw.world.content;
import :physics.geometry;
import :physics.voxels;
import :physics.contact;
import :physics.space;

export namespace vw::physics {

struct solver_tuning final {
    uint32 substeps               = 8;
    float32 contact_hertz         = 60.0f;
    float32 contact_damping       = 10.0f;
    float32 contact_margin        = 0.5f;
    float32 allowed_depth         = 0.05f;
    float32 most_correction_speed = 20.0f;
    float32 sleep_speed           = 4.0f;
    float32 sleep_seconds         = 0.5f;
    float32 sleep_depth           = 0.25f;
    float32 wake_speed            = 15.0f;
    float32 support_slope         = 0.7f;
    float32 most_mass_ratio       = 4.0f;
    float32 spin_damping          = 0.5f;
    float32 lookahead_reach       = 64.0f;
    float32 sweep_share           = 0.5f;
    float32 most_rise_speed       = 25.0f;
    float32 most_spin             = 12.0f;
    float32 squeeze_alignment     = 0.5f;
    uint32 crowd_iterations       = 4;
    float32 crowd_slop            = 0.01f;
    float32 touch_slack           = 0.05f;
};

struct solver_report final {
    uint32 awake    = 0;
    uint32 asleep   = 0;
    uint32 frozen   = 0;
    uint32 contacts = 0;
    uint32 unloaded = 0;
    uint32 swept    = 0;
    uint32 woken    = 0;
    uint32 reused   = 0;
};

class solver final {
public:
    auto step(space& bodies, const voxel_field* voxels, float32 delta_seconds, const vec3f& gravity)
        -> void;
    auto part_walkers(space& bodies, const voxel_field* voxels) -> void;

    [[nodiscard]] auto tuning() -> solver_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto report() const -> const solver_report& {
        return report_;
    }

private:
    static constexpr std::size_t lane_count = 8;
    static constexpr uint32 most_colors     = 24;
    static constexpr float32 even_travel    = 0.1f;
    static constexpr uint32 most_kept_steps = 30;

    struct lanes final {
        alignas(32) std::array<float32, lane_count> at{};
    };

    struct lane_vector final {
        lanes x;
        lanes y;
        lanes z;
    };

    struct bundle_axis final {
        lane_vector lever_a;
        lane_vector lever_b;
        lane_vector turn_a;
        lane_vector turn_b;
        lanes mass;
        lanes carried;
        lanes impulse;
    };

    struct bundle_point final {
        std::array<bundle_axis, 3> along;
        lanes depth;
    };

    struct contact_bundle final {
        std::array<lane_vector, 3> directions;
        lanes inverse_a;
        lanes inverse_b;
        lanes friction;
        lanes rigid;
        std::array<bundle_point, most_contact_points> points;
        std::array<uint32, lane_count> a{};
        std::array<uint32, lane_count> b{};
        std::array<uint32, lane_count> first_row{};
        std::array<uint32, lane_count> row_count{};
        uint32 point_count = 0;
    };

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
        float32 friction      = 0.0f;
        float32 pushed        = 0.0f;
        float32 first_rubbed  = 0.0f;
        float32 second_rubbed = 0.0f;
        uint64 key            = 0;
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
        alignas(32) std::array<float32, lane_count> at{};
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

    struct cached_touch final {
        body_contact touch;
        vec3f other_center{0.0f, 0.0f, 0.0f};
        std::array<vec3f, 3> other_axes{};
    };

    struct touch_part final {
        oriented_box box;
        float32 reach = 0.0f;
        uint32 step   = 0;
        uint32 since  = 0;
        uint32 first  = 0;
        uint32 count  = 0;
    };

    struct touch_cache final {
        touch_part bodies;
        touch_part voxels;
        spatial::aabb reached;
        cell_box cells;
        const voxel_field* field = nullptr;
        uint64 revision          = 0;
        uint32 generation        = 0;
    };

    [[nodiscard]] auto turned_impulse_(uint32 body, float32 scale, const vec3f& torque) const
        -> vec3f;
    [[nodiscard]] auto lever_of_(const contact_row& row, const vec3f& direction) const -> row_lever;
    [[nodiscard]] auto lever_mass_(const contact_row& row, std::size_t axis) const -> float32;
    [[nodiscard]] auto carried_of_(uint64 key) const -> const carried_impulse*;
    auto keep_carried_() -> void;
    auto forget_moved_touches_(space& bodies) -> void;
    [[nodiscard]] auto part_kept_(const touch_part& part, const space& bodies, uint32 index) const
        -> bool;
    [[nodiscard]] auto bodies_kept_(const space& bodies, uint32 index) const -> bool;
    [[nodiscard]] auto voxels_kept_(
        const space& bodies, const voxel_field* voxels, uint32 index
    ) const -> bool;
    auto refresh_bodies_(space& bodies, uint32 index, float32 delta_seconds) -> void;
    auto refresh_voxels_(
        space& bodies, const voxel_field* voxels, uint32 index, float32 delta_seconds
    ) -> void;
    auto replay_part_(const space& bodies, uint32 index, touch_part& part, bool fresh) -> void;
    auto collect_touches_(space& bodies, const voxel_field* voxels, float32 delta_seconds) -> void;
    auto gather_rows_(space& bodies, float32 delta_seconds) -> void;
    auto bundle_pairs_(std::size_t body_count) -> void;
    auto fill_lane_(contact_bundle& bundle, std::size_t lane, uint32 pair) -> void;
    auto substep_(float32 delta_seconds, uint32 index, const vec3f& gravity) -> void;
    auto warm_start_() -> void;
    auto solve_bundles_(float32 substep_seconds, float32 elapsed, bool push_apart) -> void;
    auto keep_impulses_() -> void;
    auto cap_contact_gains_(space& bodies) -> void;
    auto settle_(space& bodies, float32 delta_seconds) -> void;
    auto move_(space& bodies, const voxel_field* voxels) -> void;
    [[nodiscard]] auto root_(uint32 index) -> uint32;

    solver_tuning tuning_;
    solver_report report_;
    std::vector<uint32> awake_;
    std::vector<contact_row> rows_;
    std::vector<uint32> pair_starts_;
    std::vector<uint32> pair_groups_;
    std::vector<uint32> body_colors_;
    std::vector<uint32> group_counts_;
    std::vector<uint32> pair_order_;
    std::vector<contact_bundle> bundles_;
    std::vector<solver_motion> motions_;
    std::vector<solver_motion> shifts_;
    std::vector<body_contact> touching_;
    std::vector<body_id> nearby_;
    std::vector<body_frame> frames_;
    std::vector<vec3f> before_;
    std::vector<float32> reach_;
    std::vector<vec3f> before_spin_;
    std::vector<uint32> parent_;
    std::vector<uint8> moving_;
    std::vector<uint8> held_;
    std::vector<sleeping_touch> sleeping_touches_;
    std::vector<uint32> walkers_;
    std::vector<uint8> pinned_;
    std::vector<carried_slot> carried_;
    std::vector<carried_slot> next_carried_;
    std::vector<touch_cache> caches_;
    std::vector<cached_touch> cached_touches_;
    std::vector<cached_touch> fresh_touches_;
    std::vector<cached_touch> next_touches_;
    std::vector<body_contact> touches_;
    std::vector<uint32> touch_starts_;
    std::vector<uint32> refreshing_;
    std::vector<uint8> bodies_state_;
    std::vector<uint8> voxels_fresh_;
    uint32 touch_step_ = 0;
};

}  // namespace vw::physics
