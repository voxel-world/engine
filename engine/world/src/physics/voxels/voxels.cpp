module vw.world;

import std;
import vw.core;

namespace vw::physics {

auto cells_under(
    const vec3f& low, const vec3f& high, float32 cell_units
) -> cell_box {
    const auto cell = [&](float32 units) {
        return static_cast<int32>(std::floor(units / cell_units));
    };
    return {
        .low  = {cell(low.x), cell(low.y), cell(low.z)},
        .high = {cell(high.x), cell(high.y), cell(high.z)},
    };
}

auto voxel_block::load(
    const voxel_field& field, const cell_box& region
) -> bool {
    region_ = region;
    solid_.assign(region.cell_count(), 0);
    loaded_ = region.is_empty() || field.read(region, solid_);
    return loaded_;
}

}  // namespace vw::physics
