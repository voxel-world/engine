export module vw.game.worldgen:params;
import :biomes;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

struct terrain_params {
    int32 world_units_per_voxel = ecs::default_world_units_per_voxel;

    int32 world_bottom_y = ::vw::content::world_chunk_min_y * ::vw::content::stored_chunk_side;

    int32 rock_deep_y   = -64;
    int32 rock_bottom_y = -256;

    bool caves  = true;
    bool plants = true;

    int32 dungeon_depth_chunks = 4;
    int32 spawn_clearing       = 128;

    int32 bedrock_thickness = 3;

    float32 region_spacing_voxels   = 1000.0F;
    float32 region_ring_density     = 6.0F;
    float32 region_count_variation  = 0.8F;
    float32 region_radial_jitter    = 0.35F;
    float32 region_size_variation   = 0.6F;
    float32 region_bend             = 0.7F;
    float32 region_merge_chance     = 0.4F;
    float32 region_cross_ring_merge = 0.6F;
    int32 region_merge_limit        = 3;
    float32 region_stretch          = 0.8F;
    float32 region_jitter           = 0.35F;
    float32 region_warp_voxels      = 60.0F;
    float32 region_warp_frequency   = 0.004F;

    float32 height_scale          = 1.0F;
    float32 relief_warp_frequency = 0.003F;
    float32 relief_warp_voxels    = 40.0F;
    float32 landscape_frequency   = 0.003F;

    float32 moisture_frequency = 0.002F;
    float32 biome_blend        = 0.15F;
    float32 tone_blend         = 0.3F;

    float32 tree_density      = 1.0F;
    float32 grass_density     = 1.0F;
    float32 cave_density      = 0.85F;
    float32 cave_branching    = 0.5F;
    int32 dungeons_min        = 1;
    int32 dungeons_max        = 3;
    int32 dungeon_floors      = 0;
    int32 dungeon_rooms       = 0;
    float32 dungeon_branching = 0.5F;
    float32 ruins_density     = 1.0F;
    float32 graveyard_density = 0.67F;

    std::vector<terrain_biome> biomes = default_biomes();
};

}  // namespace vw::game
