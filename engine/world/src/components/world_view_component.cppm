export module vw.world:components.world_view;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :spatial;
import :residency.shells;

export namespace vw::ecs {

class world_grid_system;

struct world_view_component final {
    residency_shells shells{};
};

struct viewer_chunk_component final {
    using written_by = world_grid_system;

    vec3i chunk_coord{0, 0, 0};
};
}  // namespace vw::ecs
