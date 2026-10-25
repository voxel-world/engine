export module vw.world:systems.spatial;

import std;

import vw.core;
import vw.ecs;
import vw.physics;
import :components;
import :grid;
import :spatial;
import :light;
import :terrain;

export namespace vw::ecs {

class world;

struct voxel_ray_hit {
    entity ent;
    vec3i voxel_pos;
    vec3i empty_pos;
};

class spatial_system {
public:
    static constexpr std::string_view system_name = "spatial";

    explicit spatial_system(world& w);

    auto update(float32 dt) -> void;

    auto query_all(const spatial::frustum& f, std::vector<entity>& result_out,
                   spatial_layer_mask layer_mask = spatial_layer::all) const -> void;

    auto query_all(const spatial::ray& r, std::vector<entity>& result_out,
                   spatial_layer_mask layer_mask = spatial_layer::all) const -> void;

    auto query_all(const spatial::aabb& bounds, std::vector<entity>& result_out,
                   spatial_layer_mask layer_mask = spatial_layer::all) const -> void;

    auto query_all_any(std::span<const spatial::frustum> frustums,
                       std::vector<entity>& result_out) const -> void;

    [[nodiscard]] auto voxel_ray_cast(const spatial::ray& r, std::vector<entity>& candidates,
                                      spatial_layer_mask layer_mask = spatial_layer::all) const
        -> std::optional<voxel_ray_hit>;

    [[nodiscard]] auto closest_voxel_hit(const spatial::ray& r, std::span<const entity> among) const
        -> std::optional<voxel_ray_hit>;

    auto cleanup(entity ent) -> void;

    template <typename C>
        requires std::same_as<C, spatial_component>
    auto on_remove(entity e) -> void {
        cleanup(e);
    }

    class spatial_modifier {
    public:
        auto set_layer(spatial_layer_mask layer) -> spatial_modifier&;

    private:
        friend class spatial_system;
        spatial_modifier(spatial_system* system, entity ent);

        spatial_system* system_;
        entity entity_;
    };

    auto modify(entity ent) -> spatial_modifier;

private:
    auto update_entity(
        entity ent, spatial_component& spatial, const transform_component& transform_comp,
        const model_component* model, const collider_box* collider
    ) -> void;
    auto calculate_aabb_from_model(entity ent, const model_component& model_comp,
                                   const transform_component& transform_comp) const
        -> spatial::aabb;
    [[nodiscard]] static auto body_of_(const registry& reg, entity ent) -> const collider_box*;
    static auto calculate_aabb_from_collider(const collider_box& body,
                                             const transform_component& transform_comp)
        -> spatial::aabb;
    static auto expand_aabb_for_fat(const spatial::aabb& bounds) -> spatial::aabb;
    auto place_shape_(
        entity ent, const spatial_component& spatial, const transform_component& transform_comp,
        const model_component* model, const collider_box* collider
    ) -> void;
    [[nodiscard]] auto shape_body_(entity ent) const -> physics::body_id;
    auto gather_entities_(std::vector<entity>& out) const -> void;

    world* world_;
    dynamic_aabb_tree tree_;
    physics::space shapes_;
    std::vector<physics::body_id> shape_of_;
    mutable std::vector<physics::body_id> found_;
};

}  // namespace vw::ecs
