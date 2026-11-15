module vw.world;

import std;
import vw.core;

namespace vw::ecs {

// см. docs/architecture/world.md#мировая-сетка
auto plains_biome::height_at(
    const biome_point& at
) const -> float64 {
    return static_cast<float64>(base_height) +
        (wave_at(shape, *at.noise, at.x, at.z, 31.0) * height);
}

auto plains_biome::paint_at(
    const column_facts& column
) const -> column_paint {
    column_paint paint;
    paint.add(matter{tone_at(column, grass, "grass", 401.0), grass.made_of}, 1);
    paint.add(matter{tone_at(column, dirt, "dirt", 613.0), dirt.made_of}, dirt_depth);
    paint.cover   = cover_form_at(column, cover);
    paint.fertile = true;
    return paint;
}

}  // namespace vw::ecs
