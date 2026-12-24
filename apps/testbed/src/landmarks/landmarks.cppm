export module vw.testbed:landmarks;

import std;
import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::testbed {

// см. docs/architecture/world.md#резидентность
struct landmark_layout {
    vec2i shaft_low{96, 0};
    int32 shaft_side   = 6;
    int32 shaft_bottom = -4000;
    vec2i castle_low{-24, 96};
    vec3i castle_size{48, 32, 48};
    int32 castle_base = 3000;
};

[[nodiscard]] auto make_testbed_landmarks(int32 world_units_per_voxel, landmark_layout layout = {})
    -> std::shared_ptr<ecs::tile_decorator>;

}  // namespace vw::testbed
