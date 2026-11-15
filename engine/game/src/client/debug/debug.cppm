export module vw.game.client:debug;

import vw.game;
import std;

import vw.core;
import vw.world;

namespace vw::client {
using namespace ::vw::game;
}

export namespace vw::client {

struct debug_shape final {
    physics::oriented_box box;
    color tint;
};

[[nodiscard]] auto shown_box(
    const ecs::world& world, ecs::entity ent, const physics::oriented_box& box
) -> physics::oriented_box;
auto collect_debug_shapes(ecs::world& world, std::vector<debug_shape>& into) -> void;

}  // namespace vw::client
