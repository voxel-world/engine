module vw.world;

import std;
import vw.core;
import vw.physics;

namespace vw::ecs {

grid_voxels::grid_voxels(
    const world_grid& grid
)
    : grid_{&grid} {}

auto grid_voxels::cell_units() const -> float32 {
    return static_cast<float32>(grid_->world_units_per_voxel());
}

auto grid_voxels::chunk_of_(
    const vec3i& cell
) const -> const chunk* {
    static_assert(std::has_single_bit(static_cast<uint32>(chunk::size)));
    constexpr int32 shift = std::countr_zero(static_cast<uint32>(chunk::size));
    const vec3i coord{cell.x >> shift, cell.y >> shift, cell.z >> shift};
    if (!held_known_ || coord != held_coord_) {
        held_       = grid_->find_chunk(coord);
        held_coord_ = coord;
        held_known_ = true;
    }
    return held_;
}

auto grid_voxels::solid_at(
    const vec3i& cell
) const -> bool {
    constexpr int32 mask = chunk::size - 1;
    const chunk* held    = chunk_of_(cell);
    return held != nullptr && !held->get_voxel(cell.x & mask, cell.y & mask, cell.z & mask).is_empty();
}

// см. docs/world.md#мебель-в-чанке
auto grid_voxels::holds_fixture(
    const vec3i& cell
) const -> bool {
    constexpr int32 mask = chunk::size - 1;
    const chunk* held    = chunk_of_(cell);
    return held != nullptr && held->holds_fixture({cell.x & mask, cell.y & mask, cell.z & mask});
}

auto grid_voxels::probe(
    const vec3i& cell
) const -> physics::cell_probe {
    constexpr int32 mask = chunk::size - 1;
    const chunk* held    = chunk_of_(cell);
    if (held == nullptr) {
        return {};
    }
    const vec3i local{cell.x & mask, cell.y & mask, cell.z & mask};
    return {.solid = !held->get_voxel(local).is_empty(), .fixture = held->holds_fixture(local)};
}

auto grid_voxels::read(
    const physics::cell_box& region, std::span<uint8> solid
) const -> bool {
    const int32 units = grid_->world_units_per_voxel();
    const auto chunk_of = [&](int32 x, int32 y, int32 z) {
        return grid_->world_to_chunk_coord({x * units, y * units, z * units});
    };
    const vec3i first = chunk_of(region.low.x, 0, region.low.z);
    const vec3i last  = chunk_of(region.high.x, 0, region.high.z);
    for (int32 cx = first.x; cx <= last.x; ++cx) {
        for (int32 cz = first.z; cz <= last.z; ++cz) {
            if (!grid_->has_column({cx, cz})) {
                return false;
            }
        }
    }

    vec3i held_coord{std::numeric_limits<int32>::min(), 0, 0};
    const chunk* held = nullptr;
    for (int32 y = region.low.y; y <= region.high.y; ++y) {
        for (int32 z = region.low.z; z <= region.high.z; ++z) {
            for (int32 x = region.low.x; x <= region.high.x; ++x) {
                const vec3i at{x * units, y * units, z * units};
                const vec3i coord = grid_->world_to_chunk_coord(at);
                if (coord != held_coord) {
                    held_coord = coord;
                    held       = grid_->find_chunk(coord);
                }
                const bool filled = held != nullptr && !held->get_voxel(grid_->world_to_local_coord(at) / units).is_empty();
                solid[region.index_of({x, y, z})] = filled ? 1 : 0;
            }
        }
    }
    return true;
}

}  // namespace vw::ecs
