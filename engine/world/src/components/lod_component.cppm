export module vw.world:components.lod;

import std;

import vw.core;
import vw.ecs;

export namespace vw::ecs {

// см. docs/lod-plan.md#уровень-живёт-рядом-с-моделью
struct lod_component final {
    float32 base_distance = 0.0F;
};

}  // namespace vw::ecs
