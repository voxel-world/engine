export module vw.world:systems.placed_light;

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
