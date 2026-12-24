export module vw.game.worldgen:overworld;
import :params;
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

private:
    std::shared_ptr<const relief_noise> relief_;
};

[[nodiscard]] auto overworld_levels(std::shared_ptr<const relief_noise> relief)
    -> ecs::generation_levels;
[[nodiscard]] auto overworld_levels(terrain_params params) -> ecs::generation_levels;

}  // namespace vw::game
