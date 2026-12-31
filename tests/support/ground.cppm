export module vw.testing:ground;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

export namespace vw::testing {

struct flat_ground {
    int32 surface_y       = 20;
    int32 reach           = 2;
    int32 units_per_voxel = ecs::default_world_units_per_voxel;
    int32 view_distance   = 2;
    voxel top{color_ids::green[6]};
    voxel body{color_ids::brown[6]};
};

struct terrain_ground {
    int32 reach           = 1;
    int32 units_per_voxel = ecs::default_world_units_per_voxel;
    int32 view_distance   = 2;
};

[[nodiscard]] auto level_plains() -> game::terrain_params;

class planned_terrain {
public:
    explicit planned_terrain(game::terrain_params params, game::world_settings settings = {});

    [[nodiscard]] auto column(vec2i coord) -> ecs::terrain_column_draft;
    [[nodiscard]] auto region(content::region_id id) -> std::shared_ptr<const ecs::planned_region>;

    [[nodiscard]] auto relief() const -> const game::relief_noise& {
        return *relief_;
    }

    [[nodiscard]] auto levels() const -> const ecs::generation_levels& {
        return levels_;
    }

private:
    std::shared_ptr<const game::relief_noise> relief_;
    ecs::generation_levels levels_;
    std::mutex mutex_;
    std::unordered_map<content::region_id, std::shared_ptr<const ecs::planned_region>> regions_;
};

auto lay_ground(ecs::world& w, const flat_ground& ground = {}) -> ecs::world_grid&;

auto lay_terrain(
    ecs::world& w, std::unique_ptr<ecs::tile_builder> generator, const terrain_ground& ground = {}
) -> ecs::world_grid&;

}  // namespace vw::testing
