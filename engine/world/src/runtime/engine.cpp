module vw.world.runtime;

import std;
import vw.core;

namespace vw::runtime {

engine::engine(
    config settings
)
    : jobs_{std::make_unique<job_system>(settings.workers)}
    , world_{std::make_unique<ecs::world>(voxel_registry_)} {}
engine::~engine() = default;

auto engine::update(
    float32 delta_time
) -> void {
    world_->update(delta_time);
}
auto engine::step() -> void {
    world_->step();
}

}  // namespace vw::runtime
