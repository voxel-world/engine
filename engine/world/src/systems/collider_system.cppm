export module vw.world:systems.collider;

import std;

import vw.core;
import vw.ecs;
import :components;

export namespace vw::ecs {

class world;

class collider_system final {
public:
    static constexpr std::string_view system_name = "collider";

    explicit collider_system(world& w);

    class collider_modifier {
    public:
        auto add_box(const collider_box& box) -> collider_modifier&;
        auto set_box(std::string_view name, const collider_box& box) -> collider_modifier&;
        auto remove_box(std::string_view name) -> collider_modifier&;
        auto set_body(const vec3f& size, const vec3f& centre) -> collider_modifier&;
        auto set_passable(bool passable) -> collider_modifier&;
        auto set_collides_with(spatial_layer_mask layers) -> collider_modifier&;

    private:
        friend class collider_system;
        collider_modifier(collider_system* system, entity ent);

        collider_system* system_;
        entity entity_;
    };

    auto modify(entity ent) -> collider_modifier;
    auto update(float32 dt) -> void;

private:
    world* world_;
};

// см. docs/ENGINE.md#коллайдер
[[nodiscard]] auto body_box_of(const world& w, entity ent) -> const collider_box*;

}  // namespace vw::ecs
