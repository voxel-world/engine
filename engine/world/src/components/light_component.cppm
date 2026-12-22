export module vw.world:components.light;

import std;

import vw.core;
import :ecs;

export namespace vw::ecs {

struct light_component final {
    float32 range = 8.0F;
    vec3f offset{0.0F, 0.0F, 0.0F};
    bool reserved     = false;
    bool cast_by_self = false;
};

struct placed_light_component final {
    float32 range = 0.0F;
    vec3f offset{0.0F, 0.0F, 0.0F};
};

}  // namespace vw::ecs
