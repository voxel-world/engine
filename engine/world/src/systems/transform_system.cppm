export module vw.world:systems.transform;

import std;

import vw.core;
import vw.ecs;
import :components;
import :grid;
import :spatial;
import :light;
import :terrain;

export namespace vw::ecs {

class world;

class transform_system final {
public:
    static constexpr std::string_view system_name = "transform";

    static constexpr float32 longest_shown_step = 4.0F;

    explicit transform_system(world& w);

    auto update(float32 dt) -> void;
    // см. docs/ENGINE.md#положение-для-показа
    auto show(float32 between) -> void;
    // см. docs/ENGINE.md#доворот-показа
    auto turn_shown(entity ent, float32 yaw_radians, std::span<const entity> kept = {}) -> void;

    class transform_modifier {
    public:
        auto set_transform(const transform& transform) -> transform_modifier&;
        auto set_transform_with_matrix(const transform& transform, const mat4f& local_matrix)
            -> transform_modifier&;
        auto set_position(const vec3f& position) -> transform_modifier&;
        auto set_rotation(const quat& rotation) -> transform_modifier&;
        auto set_rotation_euler(const vec3f& euler) -> transform_modifier&;
        auto set_scale(const vec3f& scale) -> transform_modifier&;
        auto translate(const vec3f& offset) -> transform_modifier&;
        auto rotate(const vec3f& angles) -> transform_modifier&;
        auto scale(const vec3f& factor) -> transform_modifier&;
        auto mark_world_dirty() -> transform_modifier&;

    private:
        friend class transform_system;
        transform_modifier(transform_system* system, entity ent);

        auto remember_() -> void;
        auto moved_(bool local) -> transform_modifier&;

        transform_system* system_;
        entity entity_;
        transform_component* comp_;
    };

    [[nodiscard]] auto modify(entity ent) -> transform_modifier;

    template <typename C>
        requires(std::same_as<C, transform_component> || std::same_as<C, spatial_component>)
    auto on_add(entity e) -> void;

private:
    auto mark_children_world_dirty(entity ent) -> void;
    auto settle_(entity ent, transform_component& comp, uint32 depth) -> void;
    auto show_subtree_(
        entity ent, transform_component& comp, const mat4f* above, uint64 tick, float32 between,
        float32 yaw_radians = 0.0F, std::span<const entity> kept = {}
    ) -> void;
    [[nodiscard]] auto longest_shown_jump_() const -> float32;

    static constexpr uint32 most_settle_depth = 64;

    world* world_;
    uint32 subtree_stamp_ = 1;
    uint32 shown_stamp_   = 0;
    float32 shown_jump_   = 0.0F;
    float32 between_      = 0.0F;
    std::vector<entity> touched_;
    std::vector<entity> snapped_;
    std::vector<entity> blending_;
    std::vector<entity> shown_queue_;
};

}  // namespace vw::ecs
