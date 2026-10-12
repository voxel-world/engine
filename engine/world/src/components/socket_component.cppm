export module vw.world:components.socket;

import std;

import vw.core;
import vw.ecs;
import :spatial;

export namespace vw::ecs {

class animation_fsm_system;
class animation_system;
class character_controller_system;
class hierarchy_system;
class light_system;
class model_system;
class physics_system;
class socket_system;
class spatial_system;
class transform_system;
class world_grid_system;

// см. docs/ENGINE.md#сокеты
struct socket_placement {
    vec3f position{0.0F, 0.0F, 0.0F};
    quat rotation;
    vec3f scale{1.0F, 1.0F, 1.0F};
};

struct socket_attachment {
    entity item = invalid_entity;
    socket_placement own;
};

struct socket_point {
    std::string name;
    vec3f position{0.0F, 0.0F, 0.0F};
    quat rotation;
    vec3f scale{1.0F, 1.0F, 1.0F};
    std::vector<socket_attachment> attached;

    [[nodiscard]] auto holds(entity item) const -> bool {
        return std::ranges::any_of(attached, [&](const socket_attachment& one) { return one.item == item; });
    }
};

[[nodiscard]] auto place_in_socket(const socket_point& socket, const socket_placement& own) -> socket_placement;
[[nodiscard]] auto compose_placements(const socket_placement& outer, const socket_placement& inner)
    -> socket_placement;
[[nodiscard]] auto invert_placement(const socket_placement& placed) -> socket_placement;

struct socket_component final {
    socket_component() = default;

    explicit socket_component(std::vector<socket_point> sockets) : sockets_(std::move(sockets)) {}

    [[nodiscard]] auto get_sockets() const -> const std::vector<socket_point>& {
        return sockets_;
    }

    [[nodiscard]] auto find(const std::string& name) const -> const socket_point* {
        const auto it =
            std::ranges::find_if(sockets_, [&](const socket_point& sp) { return sp.name == name; });
        return it != sockets_.end() ? &(*it) : nullptr;
    }

    [[nodiscard]] auto is_occupied(const std::string& name) const -> bool {
        const auto* sp = find(name);
        return sp != nullptr && !sp->attached.empty();
    }

private:
    friend class socket_system;

    std::vector<socket_point> sockets_;
};

}  // namespace vw::ecs
