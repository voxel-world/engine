export module vw.game.worldgen:overworld;
import :params;
import :world_settings;
import :relief;
import :caves;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

// см. docs/architecture/world.md#генерация-мира
class overworld_layout final : public ecs::world_layout {
public:
    explicit overworld_layout(std::shared_ptr<const relief_noise> relief);

    [[nodiscard]] auto region_at(vec2i cell) const -> ::vw::content::region_id override;
    [[nodiscard]] auto regions_near(::vw::content::tile_coord tile) const
        -> std::vector<::vw::content::region_id> override;
    [[nodiscard]] auto raster_of(::vw::content::tile_coord tile) const
        -> ::vw::content::region_raster override;

private:
    std::shared_ptr<const relief_noise> relief_;
};

class overworld_planner final : public ecs::region_planner {
public:
    explicit overworld_planner(std::shared_ptr<const relief_noise> relief);

    [[nodiscard]] auto plan(::vw::content::region_id region) const
        -> ::vw::content::region_plan override;
    [[nodiscard]] auto plan_with_stats(::vw::content::region_id region, uint32& rejected) const
        -> ::vw::content::region_plan;

private:
    std::shared_ptr<const relief_noise> relief_;
};

[[nodiscard]] auto overworld_levels(std::shared_ptr<const relief_noise> relief)
    -> ecs::generation_levels;
[[nodiscard]] auto region_overview_size(const terrain_params& terrain, world_settings settings)
    -> int32;
[[nodiscard]] auto prototype_terrain() -> terrain_params;
[[nodiscard]] auto overworld_levels(terrain_params params, world_settings settings = {})
    -> ecs::generation_levels;

}  // namespace vw::game
