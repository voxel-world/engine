export module vw.world:systems.transform;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :systems.scheduler;
import :components;
import :grid;
import :spatial;
import :light;
import :generation;

export namespace vw::ecs {

class world;

class transform_system final {
public:
    static constexpr std::string_view system_name = "transform";
    using observed_components =
        component_list<transform_component, spatial_component, model_component>;

    static constexpr float32 longest_shown_step = 4.0F;

    explicit transform_system(world& w);

    auto update(float32 dt) -> void;
    auto show(float32) -> void;

    auto mark_world_dirty(entity ent) -> void;
    auto set_with_matrix(entity ent, const transform& placed, const mat4f& local_matrix) -> void;

    template <typename C>
        requires(
            std::same_as<C, transform_component> || std::same_as<C, spatial_component> ||
            std::same_as<C, model_component>
        )
    auto on_add(entity e) -> void;

    template <typename C>
        requires(std::same_as<C, transform_component> || std::same_as<C, model_component>)
    auto on_remove(entity e) -> void;

private:
    friend class world;
    auto suspend_(std::span<const entity> members) -> void;
    auto resume_(std::span<const entity> members) -> void;
    auto edited_(entity ent) -> void;
    auto remember_(entity ent, const transform& was, world_transform_component& placed)
        -> moving_transform_component*;
    auto moved_(
        entity ent,
        bool local,
        world_transform_component& placed,
        moving_transform_component* moving
    ) -> void;
    auto mark_children_world_dirty(entity ent) -> void;
    auto settle_requested_() -> void;
    auto settle_(entity ent, uint32 depth) -> void;
    auto show_subtree_(entity ent, const mat4f* above, uint64 tick, float32 between) -> void;
    [[nodiscard]] auto local_of_(entity ent, const transform_component& comp) const -> mat4f;
    [[nodiscard]] auto longest_shown_jump_() const -> float32;

    static constexpr uint32 most_settle_depth = 64;

    world* world_;
    component_pool<transform_component>* locals_;
    component_pool<world_transform_component>* worlds_;
    component_pool<moving_transform_component>* movings_;
    component_pool<hierarchy_component>* links_;
    uint32 subtree_stamp_ = 1;
    uint32 shown_stamp_   = 0;
    float32 shown_jump_   = 0.0F;
    std::vector<entity> touched_;
    std::vector<entity> snapped_;
    std::vector<entity> blending_;
    std::vector<entity> shown_queue_;
};

[[nodiscard]] auto shown_matrix_of(const world& w, entity ent) -> const mat4f&;
[[nodiscard]] auto shown_position_of(const world& w, entity ent) -> vec3f;
[[nodiscard]] auto world_matrix_of(const world& w, entity ent) -> const mat4f&;

}  // namespace vw::ecs
