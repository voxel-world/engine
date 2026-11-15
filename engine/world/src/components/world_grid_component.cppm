export module vw.world:components.world_grid;

import std;
import vw.world.content;

export namespace vw::ecs {

struct world_grid_component final {
    std::shared_ptr<::vw::content::chunk_volume> volume;
};

}  // namespace vw::ecs
