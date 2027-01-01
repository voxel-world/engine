module vw.world;

import std;
import vw.core;

namespace vw::ecs {

auto cell_simulation_system::update(
    float32
) -> void {
    auto& host = world_->system<world_grid_system>();
    auto* grid = host.grid();
    if (!settings_.enabled || !grid || grid->cells_.idle() || !host.generator()) {
        stats_.ready_pages    = 0;
        stats_.deferred_pages = 0;
        return;
    }
    grid->cells_.run(*grid, host.planner(), host.generator()->executor(), settings_, stats_);
}

}  // namespace vw::ecs
