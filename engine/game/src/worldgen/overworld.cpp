module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

overworld_layout::overworld_layout(
    std::shared_ptr<const relief_noise> relief
)
    : relief_{std::move(relief)} {}

auto overworld_layout::region_at(
    vec2i cell
) const -> ::vw::content::region_id {
    const float64 middle = static_cast<float64>(::vw::content::region_cell_voxels) * 0.5;
    const vec2i corner   = cell * ::vw::content::region_cell_voxels;
    return relief_->get_regions().region_at(
        static_cast<float64>(corner.x) + middle, static_cast<float64>(corner.y) + middle
    );
}

auto overworld_layout::regions_near(
    ::vw::content::tile_coord tile
) const -> std::vector<::vw::content::region_id> {
    auto near = relief_->region_field_of(tile)->ids;
    std::ranges::sort(near);
    const auto repeated = std::ranges::unique(near);
    near.erase(repeated.begin(), repeated.end());
    std::erase(near, ::vw::content::void_region);
    return near;
}

auto overworld_layout::raster_of(
    ::vw::content::tile_coord tile
) const -> ::vw::content::region_raster {
    return relief_->region_field_of(tile)->raster();
}

overworld_planner::overworld_planner(
    std::shared_ptr<const relief_noise> relief
)
    : relief_{std::move(relief)} {}

auto overworld_planner::plan(
    ::vw::content::region_id region
) const -> ::vw::content::region_plan {
    ::vw::content::region_plan made{.region = region};
    if (relief_->params().caves) {
        cave_planner{*relief_}.plan(made);
    }
    return made;
}

auto overworld_levels(
    std::shared_ptr<const relief_noise> relief
) -> ecs::generation_levels {
    ecs::generation_levels levels;
    levels.layout  = std::make_shared<const overworld_layout>(relief);
    levels.planner = std::make_shared<const overworld_planner>(relief);
    levels.tiles   = std::make_shared<const overworld_tile_builder>(relief);
    levels.objects.add(std::string{cave_object}, std::make_shared<const cave_builder>());
    return levels;
}

auto overworld_levels(
    terrain_params params
) -> ecs::generation_levels {
    return overworld_levels(std::make_shared<const relief_noise>(std::move(params)));
}

}  // namespace vw::game
