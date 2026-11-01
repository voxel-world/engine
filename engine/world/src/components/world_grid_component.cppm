export module vw.world:components.world_grid;

import std;
import vw.asset;

export namespace vw::ecs {

struct world_grid_component final {
    std::shared_ptr<asset::chunk_volume> volume;
};

}  // namespace vw::ecs
