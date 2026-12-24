export module vw.world:systems.physics;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :systems.scheduler;
import :physics;
import :components;
import :grid;
import :spatial;
import :light;
import :generation;

export namespace vw::ecs {

class world;

struct physics_stats {
    float32 step_ms            = 0.0F;
    float32 voxel_collision_ms = 0.0F;
    int32 step_count           = 0;
};

struct physics_near_body final {
    physics::body_id identity;
    physics::body_desc description;
};

struct physics_resume_motion final {
    entity owner;
    vec3f velocity{};
    vec3f spin{};
    bool was_frozen = false;
    bool erased     = false;
};

struct physics_primary_state final {
    entity owner;
    std::optional<physics::body_state> physical;
    spatial::aabb support_bounds;
    std::vector<physics_near_body> neighbors;
    std::optional<physics_resume_motion> pending;
};

struct physics_driven_state final {
    entity owner;
    entity simulation_owner;
    uint32 slot = 0;
    physics::oriented_box last;
    physics::oriented_box proposed;
    layer_mask layer = spatial_layer::none;
    bool seen        = false;
    bool active      = false;
    bool suspended   = true;
    std::optional<physics::body_state> physical;
};

struct physics_group_state final {
    entity owner;
    bool frozen = false;
};

struct physics_dormancy_state final {
    std::vector<physics_primary_state> primary;
    std::vector<physics_driven_state> driven;
    std::vector<physics_group_state> groups;
    std::vector<physics::body_id> wake_neighbors;
    uint64 grid_epoch = 0;
    std::optional<uint64> occupancy_serial;
};

enum class physics_dormancy_error : uint8 { external_owner, malformed_body };

class physics_system final {
public:
    static constexpr std::string_view system_name = "physics";
    using observed_components =
        component_list<collider_component, rigid_body_component, loose_body_component>;

    static constexpr float32 fixed_dt              = physics::step_clock::step_seconds;
    static constexpr int32 simulation_columns      = 8;
    static constexpr float32 least_loose_mass      = 0.05F;
    static constexpr std::size_t most_driven_boxes = 4;

    explicit physics_system(world& w);

    auto set_gravity(float32 g) -> void;
    [[nodiscard]] auto get_gravity() const -> float32;

    [[nodiscard]] auto space() const -> const physics::space& {
        return space_;
    }

    [[nodiscard]] auto body_of(entity ent) const -> physics::body_id;

    auto make_loose(entity ent, float32 mass) -> void;
    auto drive_box(
        entity owner,
        std::size_t slot,
        const physics::oriented_box& box,
        layer_mask layer,
        entity simulation_owner = invalid_entity
    ) -> void;
    auto push_around(const vec3f& centre, float32 radius, float32 speed) -> void;

    // см. docs/architecture/world.md#мировая-сетка
    auto add_fixed_box(entity owner, const physics::oriented_box& box, physics::layer_mask layer)
        -> physics::body_id;
    auto remove_fixed_box(physics::body_id body) -> void;
    auto set_spin(entity ent, const vec3f& spin) -> void;

    [[nodiscard]] auto solver_tuning() -> physics::solver_tuning& {
        return solver_.tuning();
    }

    [[nodiscard]] auto solver_report() const -> const physics::solver_report& {
        return solver_.report();
    }
    [[nodiscard]] static auto owner_entity(uint64 owner) -> entity;

    template <typename C>
        requires std::same_as<C, collider_component>
    auto on_remove(
        entity e
    ) -> void {
        drop_body_(e);
    }

    template <typename C>
        requires(std::same_as<C, rigid_body_component> || std::same_as<C, loose_body_component>)
    auto on_add(entity e) -> void;

    template <typename C>
        requires(std::same_as<C, rigid_body_component> || std::same_as<C, loose_body_component>)
    auto on_remove(entity e) -> void;

    auto update(float32 delta_time) -> void;
    [[nodiscard]] auto get_stats() const -> const physics_stats&;

    auto request_detailed_stats() -> void;

private:
    friend class world;
    [[nodiscard]] auto capture_dormancy_(std::span<const entity> members)
        -> std::expected<physics_dormancy_state, physics_dormancy_error>;
    auto suspend_(const physics_dormancy_state& state) -> void;
    auto resume_(std::span<const entity> members, const physics_dormancy_state& state) -> void;
    auto gate_unit_(std::span<const entity> members, std::span<const uint64> driven) -> void;
    auto refresh_viewers_() -> void;
    auto include_primary_(
        entity ent, const rigid_body_component& body, const transform_component& pose, float32 dt
    ) -> void;
    auto finish_groups_(std::span<const uint64> driven, bool publish_proposals) -> void;
    struct loose_motion final {
        vec3f velocity;
        vec3f spin;
    };
    [[nodiscard]] auto loose_motion_(
        entity ent,
        const rigid_body_component& body,
        const loose_body_component& loose,
        const loose_body_state_component& settled,
        bool was_frozen
    ) const -> loose_motion;
    struct direct_fixed final {
        physics::body_id body;
        entity owner;
    };
    std::vector<direct_fixed> direct_fixed_;
    std::vector<uint32> direct_fixed_slots_;
    struct body_shape final {
        vec3f extents{1.0F, 1.0F, 1.0F};
        vec3f offset{0.0F, 0.0F, 0.0F};
        bool passable            = false;
        layer_mask collides_with = spatial_layer::none;
    };

    auto step(float32 dt) -> void;
    [[nodiscard]] auto prediction_(entity ent, const rigid_body_component& body, float32 dt) const
        -> vec3f;
    [[nodiscard]] auto query_skin_(entity ent, const vec3f& velocity, float32 dt) -> float32;
    struct known_range final {
        std::array<int64, 6> chunks;
        bool known = false;
    };
    [[nodiscard]] auto known_bounds_(
        const spatial::aabb& bounds, std::optional<known_range>* cache = nullptr
    ) const -> bool;
    [[nodiscard]] auto outside_zones_(const spatial::aabb& bounds) const -> bool;
    auto gate_simulation_() -> void;

    struct met_box final {
        vec3f center;
        vec3f half;
    };

    [[nodiscard]] auto rests_on_body_(
        entity ent, const vec3f& position, const vec3f& half_extents, const vec3f& offset
    ) -> bool;

    auto sync_bodies_() -> void;
    auto wake_under_edits_() -> void;
    auto settle_loose_() -> void;
    auto remove_subtree_(entity ent) -> void;
    auto release_undriven_() -> void;
    auto settle_walkers_() -> void;
    [[nodiscard]] auto is_walker_(entity ent) const -> bool;

    struct driven_box final {
        entity owner;
        physics::body_id body;
        physics::oriented_box last;
        physics::oriented_box proposed;
        entity simulation_owner = invalid_entity;
        layer_mask layer        = spatial_layer::none;
        bool seen               = false;
        bool active             = false;
        bool suspended          = true;
        bool rebase_on_drive    = false;
        bool listed             = false;
    };
    auto include_driven_(driven_box& held) -> void;
    struct simulation_group final {
        entity owner = invalid_entity;
        uint64 stamp = 0;
        spatial::aabb bounds;
        vec3f centre{};
        vec3f travel{};
        float32 skin     = 0.0F;
        bool has_bounds  = false;
        bool inside_zone = false;
        bool valid       = true;
        bool angular     = false;
        bool frozen      = false;
        bool was_frozen  = false;
    };
    auto simulation_group_(entity owner) -> simulation_group&;
    auto include_frame_(simulation_group& group, const physics::oriented_box& box, bool spherical)
        -> void;
    auto publish_driven_(driven_box& held, bool rebase) -> void;
    [[nodiscard]] static auto shape_of_(const collider_component& collider)
        -> std::optional<body_shape>;
    [[nodiscard]] auto body_shape_of_(entity ent) const -> std::optional<body_shape>;
    [[nodiscard]] auto met_box_of_(physics::body_id body) const -> std::optional<met_box>;
    auto refit_body_(entity ent, const vec3f& position, const body_shape& col) -> void;
    auto drop_body_(entity ent) -> void;
    auto gather_bodies_(const spatial::aabb& bounds, layer_mask layers) -> void;

    world* world_;
    float32 gravity_         = -300.0F;
    bool detailed_requested_ = false;
    bool detailed_active_    = false;
    physics_stats stats_;
    std::vector<entity> entity_query_cache_;
    physics::space space_;
    physics::solver solver_;
    std::vector<vec3i> viewers_;
    std::vector<int32> viewer_reach_;
    std::vector<entity> fallen_;
    std::vector<entity> subtree_;
    std::optional<uint64> occupancy_seen_;
    uint64 occupancy_epoch_ = 0;
    std::vector<std::array<driven_box, most_driven_boxes>> driven_of_;
    std::vector<uint64> active_driven_;
    float32 step_seconds_ = 0.0F;
    std::vector<physics::body_id> bodies_of_;
    std::vector<physics::body_id> found_bodies_;
    std::vector<physics::body_id> loose_bodies_;
    std::vector<vec3i> edited_chunks_;
    std::vector<vec2i> edited_columns_;
    std::vector<simulation_group> simulation_groups_;
    std::vector<entity> simulation_owners_;
    std::vector<physics_resume_motion> resume_pending_;
    uint64 simulation_stamp_ = 0;
};

}  // namespace vw::ecs
