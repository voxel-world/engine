export module vw.world:components.world_view;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :spatial;

export namespace vw::ecs {

class world_grid_system;

inline constexpr uint32 default_view_distance = 8;

struct world_view_component final {
    uint32 view_distance = default_view_distance;
};

struct viewer_chunk_component final {
    using written_by = world_grid_system;

    vec3i chunk_coord{0, 0, 0};
};
}  // namespace vw::ecs
