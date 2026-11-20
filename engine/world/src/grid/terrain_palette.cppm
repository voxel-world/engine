export module vw.world:terrain.palette;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs::terrain {

inline constexpr auto grass      = color_span{color_ids::green[4].value, 5};
inline constexpr auto grass_dark = color_span{color_ids::green[0].value, 5};
inline constexpr auto grass_dry  = color_span{color_ids::green[6].value, 5};
inline constexpr auto leaves     = color_span{color_ids::green[2].value, 5};
inline constexpr auto dirt       = color_span{color_ids::brown[0].value, 5};
inline constexpr auto sand       = color_span{color_ids::brown[6].value, 5};
inline constexpr auto wood       = color_span{color_ids::amber[0].value, 5};
inline constexpr auto clay       = color_span{color_ids::amber[4].value, 5};
inline constexpr auto stone      = color_span{color_ids::gray[8].value, 5};
inline constexpr auto stone_deep = color_span{color_ids::gray[2].value, 5};
inline constexpr auto gravel     = color_span{color_ids::gray[6].value, 5};
inline constexpr auto ash        = color_span{color_ids::gray[0].value, 5};
inline constexpr auto snow       = color_span{color_ids::gray[16].value, 5};
inline constexpr auto ice        = color_span{color_ids::blue[6].value, 5};
inline constexpr auto ore_gold   = color_span{color_ids::amber[6].value, 5};
inline constexpr auto ore_iron   = color_span{color_ids::gray[10].value, 5};

inline constexpr auto bedrock   = color_ids::gray[0];
inline constexpr auto water     = color_ids::blue[4];
inline constexpr auto crystal   = voxel{color_ids::blue[8], material_ids::glow};
inline constexpr auto glowstone = voxel{color_ids::amber[8], material_ids::lamp};
inline constexpr auto magma     = voxel{color_ids::red[8], material_ids::lamp};
inline constexpr auto lava      = voxel{color_ids::red[8], material_ids::fire};

}  // namespace vw::ecs::terrain
