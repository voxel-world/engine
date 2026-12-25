export module vw.world:systems.socket;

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

class socket_system final {
public:
    static constexpr std::string_view system_name = "socket";
    using observed_components                     = component_list<socket_component>;

    explicit socket_system(world& w);

    auto attach(entity holder, const std::string& socket_name, entity child) -> void;
    auto detach(entity holder, const std::string& socket_name) -> void;
    auto detach(entity holder, const std::string& socket_name, entity child) -> void;
    auto move_socket(entity holder, const std::string& socket_name, const socket_placement& to)
        -> void;
    auto add_socket(
        entity holder,
        const std::string& name,
        const vec3f& position = {},
        const quat& rotation  = {},
        const vec3f& scale    = vec3f{1, 1, 1}
    ) -> void;
    auto remove_socket(entity holder, const std::string& name) -> void;
    auto cleanup(entity ent) -> void;
    auto update(float32 dt) -> void;

    template <typename C>
        requires std::same_as<C, socket_component>
    auto on_remove(
        entity e
    ) -> void {
        cleanup(e);
    }

private:
    world* world_;
};

}  // namespace vw::ecs
