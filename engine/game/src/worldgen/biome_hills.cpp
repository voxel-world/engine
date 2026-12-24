module vw.game.worldgen;

import std;
import vw.core;
import vw.world;

namespace vw::game {

// см. docs/architecture/world.md#мировая-сетка
auto hills_biome::height_at(
    const biome_point& at
) const -> float64 {
    return static_cast<float64>(base_height) +
        (wave_at(shape, *at.noise, at.x, at.z, 3.0) * height);
}

auto hills_biome::paint_at(
    const column_facts& column
) const -> column_paint {
    column_paint paint;
    if (column.slope >= stone_slope) {
        paint.add(voxel{tone_at(column, stone, "stone", 827.0), stone.material}, stone_depth);
        return paint;
    }
    paint.add(voxel{tone_at(column, grass, "grass", 401.0), grass.material}, 1);
    paint.add(voxel{tone_at(column, dirt, "dirt", 613.0), dirt.material}, dirt_depth);
    paint.cover   = cover_form_at(column, cover);
    paint.fertile = true;
    return paint;
}

}  // namespace vw::game
