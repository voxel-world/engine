export module vw.testing:ground;

import std;

import vw.core;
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

[[nodiscard]] auto level_plains() -> game::perlin_terrain_generator::params;

auto lay_ground(ecs::world& w, const flat_ground& ground = {}) -> ecs::world_grid&;

auto lay_terrain(
    ecs::world& w,
    std::unique_ptr<ecs::terrain_generator> generator,
    const terrain_ground& ground = {}
) -> ecs::world_grid&;

}  // namespace vw::testing
