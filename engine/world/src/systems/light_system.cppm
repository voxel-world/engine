export module vw.world:systems.light;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :systems.scheduler;
import :components;
import :grid;
import :spatial;
import :light;
import :terrain;

export namespace vw::ecs {

class world;

class light_system final {
public:
    static constexpr std::string_view system_name = "light";
    using observed_components                     = component_list<light_component>;

    explicit light_system(world& w);

    auto update(float32 dt) -> void;

    template <typename C>
        requires std::same_as<C, light_component>
    auto on_add(entity e) -> void;

private:
    world* world_;
};

class placed_light_system final {
public:
    static constexpr std::string_view system_name = "placed_light";

    explicit placed_light_system(world& w);

    auto update(float32 dt) -> void;

private:
    world* world_;
    std::vector<entity> held_;
    std::vector<entity> seen_;
};

}  // namespace vw::ecs
