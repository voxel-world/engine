export module vw.testbed:landmarks;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

export namespace vw::testbed {

// см. docs/architecture/world.md#резидентность
struct landmark_layout {
    vec2i shaft_low{96, 0};
    int32 shaft_side   = 6;
    int32 shaft_bottom = -4000;
    vec2i tower_low{-24, 96};
    vec3i tower_size{48, 32, 48};
    int32 tower_base = 3000;
    vec2i home_castle{0, -270};
    int32 castle_side = 200;
};

auto add_testbed_landmarks(
    ecs::generation_levels& levels,
    std::shared_ptr<const game::relief_noise> relief,
    landmark_layout layout = {}
) -> void;

}  // namespace vw::testbed
