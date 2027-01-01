module vw.game.worldgen;

import std;
import vw.core;
import vw.world;

namespace vw::game {

namespace {

auto ground_tones(
    color_span row, float32 from, float32 to, material_id material
) -> tone_ramp {
    return {.row = row, .from = from, .to = to, .material = material};
}

}  // namespace

landform_biome::landform_biome(
    landform profile
)
    : kind{profile} {
    constexpr float32 low       = 0.24F;
    constexpr float32 rolling   = 0.50F;
    constexpr float32 high      = 0.76F;
    constexpr float32 dry       = 0.36F;
    constexpr float32 temperate = 0.50F;
    constexpr float32 wet       = 0.64F;

    switch (kind) {
        case landform::desert:
            name          = "desert";
            climate       = {low, dry};
            base_height   = 11;
            height        = 13.0F;
            shape         = {.frequency = 0.019F, .octaves = 2, .persistence = 0.35F};
            surface       = ground_tones(color_ids::brown, 7, 10, material_ids::sand);
            surface_depth = 4;
            soil          = ground_tones(color_ids::amber, 6, 9, material_ids::sandstone);
            stone         = soil;
            break;
        case landform::plains:
            name        = "plains";
            climate     = {low, temperate};
            base_height = 14;
            height      = 8.0F;
            cover       = {.density = 0.31F, .patch_frequency = 0.13F, .flower_share = 0.03F};
            woods       = {.density = 0.08F, .fill = 0.38F, .lone_trees = 0.008F};
            break;
        case landform::marsh:
            name          = "marsh";
            climate       = {low, wet};
            base_height   = 5;
            height        = 5.0F;
            shape         = {.frequency = 0.043F, .octaves = 3, .persistence = 0.35F};
            surface       = ground_tones(color_ids::brown, 0, 3, material_ids::peat);
            surface_depth = 2;
            soil          = ground_tones(color_ids::amber, 2, 5, material_ids::clay);
            cover         = {.density = 0.55F, .patch_frequency = 0.075F, .flower_share = 0.005F};
            woods         = {
                        .density    = 0.18F,
                        .fill       = 0.28F,
                        .lone_trees = 0.012F,
                        .tree       = {.min_height = 6, .max_height = 12, .branch_reach = 0.55F}
            };
            woods.tree.leaves = ground_tones(color_ids::green, 0, 3, material_ids::leaves);
            break;
        case landform::steppe:
            name             = "steppe";
            climate          = {rolling, dry};
            base_height      = 21;
            height           = 14.0F;
            shape            = {.frequency = 0.006F, .octaves = 3, .persistence = 0.35F};
            surface          = ground_tones(color_ids::amber, 8, 10, material_ids::dry_grass);
            stone            = ground_tones(color_ids::gray, 10, 14, material_ids::gravel);
            stone_slope      = 0.7F;
            cover            = {.density = 0.18F, .patch_frequency = 0.04F, .flower_share = 0.008F};
            woods.lone_trees = 0.004F;
            break;
        case landform::hills:
            name            = "hills";
            climate         = {rolling, temperate};
            base_height     = 21;
            height          = 24.0F;
            shape.frequency = 0.014F;
            surface         = ground_tones(color_ids::green, 3, 6, material_ids::grass);
            cover           = {.density = 0.23F, .patch_frequency = 0.15F, .flower_share = 0.02F};
            woods           = {.density = 0.32F, .fill = 0.52F, .lone_trees = 0.016F};
            break;
        case landform::forest:
            name        = "forest";
            climate     = {rolling, wet};
            base_height = 20;
            height      = 16.0F;
            surface     = ground_tones(color_ids::green, 0, 3, material_ids::grass);
            soil        = ground_tones(color_ids::brown, 1, 4, material_ids::dirt);
            cover       = {.density = 0.28F, .patch_frequency = 0.09F, .flower_share = 0.01F};
            woods       = {
                      .density    = 0.76F,
                      .fill       = 0.82F,
                      .lone_trees = 0.08F,
                      .tree       = {.min_height = 13, .max_height = 23, .crown_share = 0.24F}
            };
            break;
        case landform::badlands:
            name        = "badlands";
            climate     = {high, dry};
            base_height = 23;
            height      = 54.0F;
            shape       = {.frequency = 0.007F, .octaves = 3, .persistence = 0.36F};
            surface     = ground_tones(color_ids::red, 7, 10, material_ids::clay);
            soil        = ground_tones(color_ids::amber, 4, 8, material_ids::sandstone);
            stone       = soil;
            stone_depth = 8;
            break;
        case landform::mountains:
            name        = "mountains";
            climate     = {high, temperate};
            base_height = 25;
            height      = 72.0F;
            shape       = {.frequency = 0.008F, .octaves = 4, .persistence = 0.43F};
            surface     = ground_tones(color_ids::gray, 11, 15, material_ids::gravel);
            soil        = stone;
            stone_slope = 0.8F;
            woods       = {
                      .density    = 0.08F,
                      .fill       = 0.24F,
                      .lone_trees = 0.006F,
                      .tree       = {.min_height = 6, .max_height = 11}
            };
            break;
        case landform::alpine:
            name          = "alpine";
            climate       = {high, wet};
            base_height   = 37;
            height        = 88.0F;
            shape         = {.frequency = 0.006F, .octaves = 4, .persistence = 0.4F};
            surface       = ground_tones(color_ids::gray, 16, 18, material_ids::snow);
            surface_depth = 2;
            soil          = ground_tones(color_ids::blue, 7, 10, material_ids::ice);
            stone_slope   = 1.4F;
            break;
    }
}

auto landform_biome::height_at(
    const biome_point& at
) const -> float64 {
    const float64 scale = shape.frequency;
    float64 rise;
    if (kind == landform::mountains || kind == landform::alpine) {
        const float64 ridges = at.noise->ridged(
            at.x * scale + 91.0, at.z * scale + 23.0, shape.octaves, shape.persistence
        );
        rise = ridges * ridges;
    } else {
        rise = wave_at(shape, *at.noise, at.x, at.z, 31.0);
        if (kind == landform::desert) {
            const float64 phase = (at.x + 0.35 * at.z) * scale + rise * 0.4;
            rise                = 0.5 + 0.5 * std::sin(phase * 2.0 * std::numbers::pi_v<float64>);
        } else if (kind == landform::badlands) {
            const float64 tier  = rise * 5.0;
            const float64 shelf = std::floor(tier);
            rise                = (shelf + smoothstep(0.35, 0.68, tier - shelf)) / 5.0;
        }
    }
    return static_cast<float64>(base_height) + rise * height;
}

auto landform_biome::paint_at(
    const column_facts& column
) const -> column_paint {
    column_paint paint;
    if (column.slope >= stone_slope) {
        paint.add(voxel{tone_at(column, stone, "stone", 827.0), stone.material}, stone_depth);
        return paint;
    }
    paint.add(
        voxel{tone_at(column, surface, surface_key(), 401.0), surface.material}, surface_depth
    );
    paint.add(voxel{tone_at(column, soil, "dirt", 613.0), soil.material}, dirt_depth);
    if (cover.density > 0.0F) {
        paint.cover = cover_form_at(column, cover);
    }
    paint.fertile = (woods.density > 0.0F || woods.lone_trees > 0.0F) &&
        (kind != landform::mountains ||
         static_cast<float32>(column.surface - base_height) < height * 0.25F);
    return paint;
}

auto prototype_biomes() -> std::vector<terrain_biome> {
    return {
        landform_biome{landform::desert},
        landform_biome{landform::plains},
        landform_biome{landform::marsh},
        landform_biome{landform::steppe},
        landform_biome{landform::hills},
        landform_biome{landform::forest},
        landform_biome{landform::badlands},
        landform_biome{landform::mountains},
        landform_biome{landform::alpine}
    };
}

auto stock_biome(
    const terrain_biome& biome
) -> terrain_biome {
    return std::visit(
        [](const auto& tuned) -> terrain_biome {
            using Biome = std::remove_cvref_t<decltype(tuned)>;
            if constexpr (std::is_same_v<Biome, landform_biome>) {
                return landform_biome{tuned.kind};
            } else {
                return Biome{};
            }
        },
        biome
    );
}

}  // namespace vw::game
