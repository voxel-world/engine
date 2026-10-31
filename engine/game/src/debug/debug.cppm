export module vw.game:debug;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

// см. docs/architecture/game-ai.md#ии-и-арена
export namespace vw::game {

struct debug_shape final {
    physics::oriented_box box;
    color tint;
};

[[nodiscard]] auto shown_box(const ecs::world& world, ecs::entity ent, const physics::oriented_box& box)
    -> physics::oriented_box;
auto collect_debug_shapes(ecs::world& world, std::vector<debug_shape>& into) -> void;

}  // namespace vw::game
