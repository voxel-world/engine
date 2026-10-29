export module vw.world:components.light;

import std;

import vw.core;
import vw.ecs;
import :spatial;

export namespace vw::ecs {

struct light_component final {
    vec3f color{1.0F, 1.0F, 1.0F};
    float32 intensity = 1.0F;
    float32 range     = 10.0F;
};

struct blob_shadow_component final {
    float32 radius   = 12.0F;
    float32 fall     = 48.0F;
    float32 strength = 0.55F;
};

}  // namespace vw::ecs
