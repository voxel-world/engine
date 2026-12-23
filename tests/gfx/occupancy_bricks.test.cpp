#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.gfx;

using namespace vw;

namespace {

constexpr int32 side = vw::content::voxel_occupancy::side;

auto scattered() -> vw::content::voxel_occupancy {
    vw::content::voxel_occupancy solid;

    std::mt19937 rng{11};
    std::uniform_int_distribution<int32> place{0, side - 1};
    for (int32 i = 0; i < 3000; ++i) {
        solid.set_row(place(rng), place(rng), uint64{1} << place(rng));
    }
    for (int32 y = 0; y < 9; ++y) {
        for (int32 z = 0; z < side; ++z) {
            solid.set_row(y, z, ~uint64{0});
        }
    }
    return solid;
}

auto any_in(
    const vw::content::voxel_occupancy& solid, vec3i cell, int32 level
) -> bool {
    const int32 span = 1 << level;
    for (int32 z = 0; z < span; ++z) {
        for (int32 y = 0; y < span; ++y) {
            for (int32 x = 0; x < span; ++x) {
                if (solid.test((cell.x * span) + x, (cell.y * span) + y, (cell.z * span) + z)) {
                    return true;
                }
            }
        }
    }
    return false;
}

}  // namespace

TEST_CASE(
    "every brick bit says whether its cell holds anything solid", "[occupancy]"
) {
    const auto solid = std::make_unique<vw::content::voxel_occupancy>(scattered());

    for (int32 level = 0; level < gfx::occupancy_clipmap_layout::level_count; ++level) {
        std::vector<uint8> bricks(vw::content::occupancy_brick_count(level));
        vw::content::pack_occupancy_bricks(*solid, level, bricks);

        const int32 cells  = side >> level;
        const int32 across = cells / 2;
        REQUIRE(across == gfx::occupancy_clipmap_layout::bricks_per_chunk(level));

        for (int32 z = 0; z < cells; ++z) {
            for (int32 y = 0; y < cells; ++y) {
                for (int32 x = 0; x < cells; ++x) {
                    const vec3i cell{x, y, z};
                    const auto brick = static_cast<std::size_t>(
                        (x / 2) + (across * ((y / 2) + (across * (z / 2))))
                    );
                    const bool packed =
                        ((bricks[brick] >> gfx::occupancy_brick_bit(cell)) & 1U) != 0;

                    REQUIRE(packed == any_in(*solid, cell, level));
                }
            }
        }
    }
}

TEST_CASE(
    "a grown brick bit says whether its cell or a cell next to it holds anything", "[occupancy]"
) {
    auto sparse = std::make_unique<vw::content::voxel_occupancy>();
    for (const vec3i voxel :
         {vec3i{0, 0, 0}, vec3i{17, 30, 45}, vec3i{63, 40, 8}, vec3i{33, 63, 63}}) {
        sparse->set_row(voxel.y, voxel.z, uint64{1} << voxel.x);
    }
    const auto dense = std::make_unique<vw::content::voxel_occupancy>(scattered());

    for (const auto* solid : {sparse.get(), dense.get()}) {
        for (const int32 level : {0, 2}) {
            std::vector<uint8> bricks(vw::content::occupancy_brick_count(level));
            vw::content::pack_grown_occupancy_bricks(*solid, level, bricks);

            const int32 cells  = side >> level;
            const int32 across = cells / 2;
            for (int32 z = 0; z < cells; ++z) {
                for (int32 y = 0; y < cells; ++y) {
                    for (int32 x = 0; x < cells; ++x) {
                        bool near = false;
                        for (int32 dz = -1; dz <= 1; ++dz) {
                            for (int32 dy = -1; dy <= 1; ++dy) {
                                for (int32 dx = -1; dx <= 1; ++dx) {
                                    const vec3i next{x + dx, y + dy, z + dz};
                                    const bool inside = next.x >= 0 && next.y >= 0 && next.z >= 0 &&
                                        next.x < cells && next.y < cells && next.z < cells;
                                    near = near || (inside && any_in(*solid, next, level));
                                }
                            }
                        }
                        const auto brick = static_cast<std::size_t>(
                            (x / 2) + (across * ((y / 2) + (across * (z / 2))))
                        );
                        const bool packed =
                            ((bricks[brick] >> gfx::occupancy_brick_bit({x, y, z})) & 1U) != 0;

                        REQUIRE(packed == near);
                    }
                }
            }
        }
    }
}
