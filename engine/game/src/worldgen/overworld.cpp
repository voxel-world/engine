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
    uint32 rejected = 0;
    return plan_with_stats(region, rejected);
}

auto overworld_planner::plan_with_stats(
    ::vw::content::region_id region, uint32& rejected
) const -> ::vw::content::region_plan {
    ::vw::content::region_plan made{.region = region};
    rejected = relief_->settings().prototype ? structure_planner{*relief_}.plan(made) : 0U;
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
    if (relief->settings().prototype) {
        add_structure_builders(levels.objects);
    }
    levels.objects.add(std::string{cave_object}, std::make_shared<const cave_builder>());
    return levels;
}

auto region_overview_size(
    const terrain_params& terrain, world_settings settings
) -> int32 {
    constexpr int32 tile = ::vw::content::tile_side_voxels;
    constexpr int32 side = ::vw::content::world_tiles_side;
    if (!settings.region_radius)
        return tile * side;
    const auto ring    = *settings.region_radius;
    const bool crosses = ring > 0 && terrain.region_merge_limit > 1 &&
        terrain.region_merge_chance > 0 && terrain.region_cross_ring_merge > 0;
    const float64 radius = (ring + (crosses ? 1 : 0) + 1.4) * terrain.region_spacing_voxels;
    const int32 tiles    = static_cast<int32>(std::ceil(2.0 * radius / tile));
    return std::clamp(tiles, 1, side) * tile;
}

auto prototype_terrain() -> terrain_params {
    terrain_params params;
    params.region_spacing_voxels = 640.0F;
    params.region_warp_voxels    = 120.0F;
    params.biome_blend           = 0.12F;
    params.tone_blend            = 0.15F;
    params.biomes                = prototype_biomes();
    return params;
}

auto overworld_levels(
    terrain_params params, world_settings settings
) -> ecs::generation_levels {
    return overworld_levels(std::make_shared<const relief_noise>(std::move(params), settings));
}

}  // namespace vw::game
