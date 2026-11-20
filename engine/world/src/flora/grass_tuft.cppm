export module vw.world:flora.grass;
import :grid.cell;
import :terrain.generator;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

inline constexpr int32 grass_tuft_footprint   = default_world_units_per_voxel;
inline constexpr int32 grass_tuft_min_height  = 2;
inline constexpr int32 grass_tuft_height_step = 2;
inline constexpr int32 grass_tuft_max_height  = 7;
inline constexpr int32 grass_stalk_width      = 2;
inline constexpr int32 flower_min_height      = 6;
inline constexpr int32 flower_max_height      = grass_tuft_max_height;

// см. docs/architecture/world.md#мировая-сетка
[[nodiscard]] auto grow_grass_tuft(::vw::content::model_registry& models, uint8 form, color_id look)
    -> ::vw::content::model_resource;

}  // namespace vw::ecs
