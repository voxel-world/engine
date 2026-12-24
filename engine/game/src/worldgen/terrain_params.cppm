export module vw.game.worldgen:params;
import :biomes;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

struct terrain_params {
    uint32 seed                 = 42;
    int32 world_units_per_voxel = ecs::default_world_units_per_voxel;

    int32 world_bottom_y  = ::vw::content::world_chunk_min_y * ::vw::content::stored_chunk_side;
    int32 island_bottom_y = -448;

    int32 rock_deep_y   = -64;
    int32 rock_bottom_y = -256;

    bool caves  = true;
    bool plants = true;

    int32 dungeon_depth_chunks = 4;
    int32 spawn_clearing       = 128;

    int32 bedrock_thickness = 3;

    bool island                   = true;
    float32 region_spacing_voxels = 1000.0F;
    float32 region_jitter         = 0.35F;
    float32 region_warp_voxels    = 60.0F;
    float32 region_warp_frequency = 0.004F;
    float32 island_taper_voxels   = 128.0F;
    int32 island_min_thickness    = 6;
    float32 island_jag_voxels     = 10.0F;
    float32 island_jag_frequency  = 0.03F;

    float32 relief_warp_frequency = 0.003F;
    float32 relief_warp_voxels    = 40.0F;
    float32 landscape_frequency   = 0.003F;

    float32 moisture_frequency = 0.002F;
    float32 biome_blend        = 0.15F;
    float32 tone_blend         = 0.3F;

    std::vector<terrain_biome> biomes = default_biomes();
};

}  // namespace vw::game
