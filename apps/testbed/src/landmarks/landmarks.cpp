module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::testbed {

namespace {

constexpr int32 side = ecs::chunk::size;

auto floor_div(
    int32 value, int32 by
) -> int32 {
    return value >= 0 ? value / by : -((-value + by - 1) / by);
}

class testbed_landmarks final : public ecs::tile_decorator {
public:
    testbed_landmarks(
        int32 units, landmark_layout layout
    )
        : units_{units}, layout_{layout} {}

    auto decorate(
        ::vw::content::tile_coord, std::span<ecs::terrain_column_draft> columns
    ) -> void override {
        for (auto& column : columns) {
            carve_shaft_(column);
            build_castle_(column);
        }
    }

private:
    auto chunk_at_(
        ecs::terrain_column_draft& column, int32 y
    ) -> ecs::terrain_chunk_draft* {
        return column.chunk_at(y, units_);
    }

    template <typename Each>
    auto for_box_(
        ecs::terrain_column_draft& column, vec3i low, vec3i high, Each&& each
    ) -> void {
        const vec3i origin{column.coord.x * side, 0, column.coord.y * side};
        const int32 x0 = std::max(low.x, origin.x);
        const int32 x1 = std::min(high.x, origin.x + side - 1);
        const int32 z0 = std::max(low.z, origin.z);
        const int32 z1 = std::min(high.z, origin.z + side - 1);
        if (x0 > x1 || z0 > z1) {
            return;
        }
        for (int32 cy = floor_div(low.y, side); cy <= floor_div(high.y, side); ++cy) {
            auto* chunk = chunk_at_(column, cy);
            if (chunk == nullptr) {
                continue;
            }
            const int32 y0 = std::max(low.y, cy * side);
            const int32 y1 = std::min(high.y, (cy * side) + side - 1);
            for (int32 y = y0; y <= y1; ++y) {
                for (int32 z = z0; z <= z1; ++z) {
                    for (int32 x = x0; x <= x1; ++x) {
                        const vec3i cell{x, y, z};
                        each(*chunk, cell, vec3i{x - origin.x, y - (cy * side), z - origin.z});
                    }
                }
            }
        }
    }

    auto carve_shaft_(
        ecs::terrain_column_draft& column
    ) -> void {
        const vec3i low{layout_.shaft_low.x, layout_.shaft_bottom, layout_.shaft_low.y};
        const vec3i high{
            layout_.shaft_low.x + layout_.shaft_side - 1,
            top_of_(column),
            layout_.shaft_low.y + layout_.shaft_side - 1
        };
        if (high.y < low.y) {
            return;
        }
        const voxel lamp{color_ids::amber[8], material_ids::lamp};
        for_box_(column, low, high, [&](ecs::terrain_chunk_draft& chunk, vec3i cell, vec3i local) {
            const voxel value = cell.y == low.y ? lamp : voxel{};
            static_cast<void>(chunk.voxels.set_voxel(local, value));
        });
    }

    auto build_castle_(
        ecs::terrain_column_draft& column
    ) -> void {
        const vec3i low{layout_.castle_low.x, layout_.castle_base, layout_.castle_low.y};
        const vec3i high = low + layout_.castle_size - vec3i{1, 1, 1};
        const voxel stone{color_ids::gray[10]};
        const voxel roof{color_ids::gray[4]};
        for_box_(column, low, high, [&](ecs::terrain_chunk_draft& chunk, vec3i cell, vec3i local) {
            const bool floor = cell.y < low.y + 2;
            const bool top   = cell.y > high.y - 2;
            const bool wall  = cell.x < low.x + 2 || cell.x > high.x - 2 || cell.z < low.z + 2 ||
                cell.z > high.z - 2;
            const bool door = cell.z < low.z + 2 &&
                std::abs(cell.x - (low.x + (layout_.castle_size.x / 2))) < 3 &&
                cell.y < low.y + 8 && !floor;
            if (floor || top) {
                static_cast<void>(chunk.voxels.set_voxel(local, top ? roof : stone));
            } else if (wall && !door) {
                static_cast<void>(chunk.voxels.set_voxel(local, stone));
            }
        });
    }

    [[nodiscard]] auto top_of_(
        const ecs::terrain_column_draft& column
    ) const -> int32 {
        int32 top = std::numeric_limits<int32>::lowest();
        for (const auto& chunk : column.chunks) {
            if (chunk.coord.y * side < layout_.castle_base - side) {
                top = std::max(top, (chunk.coord.y * side) + side - 1);
            }
        }
        return top;
    }

    int32 units_;
    landmark_layout layout_;
};

}  // namespace

auto make_testbed_landmarks(
    int32 world_units_per_voxel, landmark_layout layout
) -> std::shared_ptr<ecs::tile_decorator> {
    return std::make_shared<testbed_landmarks>(world_units_per_voxel, layout);
}

}  // namespace vw::testbed
