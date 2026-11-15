export module vw.world:components.spatial;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :spatial;

export namespace vw::ecs {

class spatial_system;

struct spatial_component final {
    layer_mask layer = spatial_layer::prop;
};

struct spatial_bounds_component final {
    using written_by = spatial_system;

    spatial::aabb bounds;
};

}  // namespace vw::ecs
