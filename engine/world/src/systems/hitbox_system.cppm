export module vw.world:systems.hitbox;

import std;

import vw.core;
import vw.ecs;
import :components;

export namespace vw::ecs {

class world;

class hitbox_system final {
public:
    static constexpr std::string_view system_name = "hitbox";

    explicit hitbox_system(world& w);

    class hitbox_modifier {
    public:
        auto add_box(const hitbox& box) -> hitbox_modifier&;
        auto set_box(std::string_view name, const hitbox& box) -> hitbox_modifier&;
        auto remove_box(std::string_view name) -> hitbox_modifier&;

    private:
        friend class hitbox_system;
        hitbox_modifier(hitbox_system* system, entity ent);

        hitbox_system* system_;
        entity entity_;
    };

    auto modify(entity ent) -> hitbox_modifier;
    auto update(float32 dt) -> void;

private:
    world* world_;
};

}  // namespace vw::ecs
