export module vw.world:systems.physics;

import std;

import vw.core;
import vw.ecs;
import :systems.scheduler;
import vw.physics;
import :components;
import :grid;
import :spatial;
import :light;
import :terrain;

export namespace vw::ecs {

class world;

struct physics_stats {
    float32 step_ms             = 0.0F;
    float32 voxel_collision_ms  = 0.0F;
    int32 step_count            = 0;
};

class physics_system final {
public:
    static constexpr std::string_view system_name = "physics";
    using observed_components = component_list<collider_component>;

    static constexpr float32 fixed_dt               = physics::step_clock::step_seconds;
    static constexpr int32 simulation_columns       = 8;
    static constexpr float32 least_loose_mass       = 0.05F;
    static constexpr std::size_t most_driven_boxes  = 4;

    explicit physics_system(world& w);

    auto set_gravity(float32 g) -> void;
    [[nodiscard]] auto get_gravity() const -> float32;

    // см. docs/physics-plan.md#1-запросы
    [[nodiscard]] auto space() const -> const physics::space& {
        return space_;
    }

    [[nodiscard]] auto body_of(entity ent) const -> physics::body_id;

    auto make_loose(entity ent, float32 mass) -> void;
    auto drive_box(entity owner, std::size_t slot, const physics::oriented_box& box, spatial_layer_mask layer)
        -> void;
    auto push_around(const vec3f& centre, float32 radius, float32 speed) -> void;

    // см. docs/world.md#мебель-в-чанке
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
    auto on_remove(entity e) -> void {
        drop_body_(e);
    }

    auto update(float32 delta_time) -> void;
    [[nodiscard]] auto get_stats() const -> const physics_stats&;

    auto request_detailed_stats() -> void;


    class rigid_body_modifier {
    public:
        auto set_velocity(const vec3f& vel) -> rigid_body_modifier&;
        auto set_gravity_scale(float32 scale) -> rigid_body_modifier&;
        auto add_impulse(const vec3f& impulse) -> rigid_body_modifier&;
        auto add_external_impulse(const vec3f& impulse) -> rigid_body_modifier&;
        auto set_drag(float32 drag) -> rigid_body_modifier&;
        auto set_mass(float32 mass) -> rigid_body_modifier&;
        auto set_shoving(bool shoving) -> rigid_body_modifier&;
        auto set_wish_velocity(const vec3f& planar) -> rigid_body_modifier&;
        auto launch(float32 vertical_speed) -> rigid_body_modifier&;
        auto set_ground_friction(float32 slowing_per_second) -> rigid_body_modifier&;
        auto soften_descent(
            entity model, float32 seconds, float32 seconds_in_the_air, float32 lift_limit
        ) -> rigid_body_modifier&;

    private:
        friend class physics_system;
        rigid_body_modifier(physics_system* system, entity ent);

        physics_system* system_;
        entity entity_;
    };

    auto modify(entity ent) -> rigid_body_modifier;

private:
    struct body_shape final {
        vec3f extents{1.0F, 1.0F, 1.0F};
        vec3f offset{0.0F, 0.0F, 0.0F};
        bool passable                    = false;
        spatial_layer_mask collides_with = spatial_layer::none;
    };

    auto step(float32 dt) -> void;
    [[nodiscard]] auto are_chunks_loaded(const vec3f& position, const vec3f& extents) const -> bool;

    struct met_box final {
        vec3f center;
        vec3f half;
    };

    auto ease_model_descent_(float32 seconds_passed) -> void;

    [[nodiscard]] auto rests_on_body_(
        entity ent, const vec3f& position, const vec3f& half_extents, const vec3f& offset
    ) -> bool;

    auto sync_bodies_() -> void;
    auto wake_under_edits_() -> void;
    [[nodiscard]] auto outside_zones_(const vec3f& position) const -> bool;
    auto settle_loose_() -> void;
    auto remove_subtree_(entity ent) -> void;
    auto release_undriven_() -> void;
    auto settle_walkers_() -> void;
    [[nodiscard]] auto is_walker_(entity ent) const -> bool;

    struct driven_box final {
        entity owner;
        physics::body_id body;
        physics::oriented_box last;
        bool seen = false;
    };
    [[nodiscard]] static auto shape_of_(const collider_component& collider) -> std::optional<body_shape>;
    [[nodiscard]] auto body_shape_of_(entity ent) const -> std::optional<body_shape>;
    [[nodiscard]] auto met_box_of_(physics::body_id body) const -> std::optional<met_box>;
    auto refit_body_(entity ent, const vec3f& position, const body_shape& col) -> void;
    auto drop_body_(entity ent) -> void;
    auto gather_bodies_(const spatial::aabb& bounds, spatial_layer_mask layers) -> void;

    world* world_;
    float32 gravity_          = -300.0F;
    bool detailed_requested_  = false;
    bool detailed_active_     = false;
    physics_stats stats_;
    std::vector<entity> entity_query_cache_;
    physics::space space_;
    physics::solver solver_;
    std::vector<vec3i> viewers_;
    std::vector<int32> viewer_reach_;
    std::vector<entity> fallen_;
    std::vector<entity> subtree_;
    std::optional<uint64> occupancy_seen_;
    std::vector<std::array<driven_box, most_driven_boxes>> driven_of_;
    float32 step_seconds_ = 0.0F;
    std::vector<physics::body_id> bodies_of_;
    std::vector<physics::body_id> found_bodies_;
    std::vector<physics::body_id> loose_bodies_;
    std::vector<vec3i> edited_chunks_;
};

}  // namespace vw::ecs
