export module vw.world:components.lod;

import std;

import vw.core;
import vw.world.content;
import :ecs;

export namespace vw::ecs {

struct lod_component final {
    float32 base_distance = 0.0F;
};

}  // namespace vw::ecs
