#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.physics;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 side = 64;

auto ground_chunk(world& w) -> std::shared_ptr<asset::chunk_volume> {
    auto model = w.resource<asset::model_registry>().create_unnamed(side, side, side);
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            model->set_voxel(x, 0, z, voxels::brown[4]);
        }
    }
    return std::make_shared<asset::chunk_volume>(model);
}

}  // namespace

// см. docs/physics-plan.md#принципы
TEST_CASE("physics reads the grid's voxels as the grid holds them", "[world][physics]") {
    world w;
    world_grid grid{w};
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    static_cast<void>(grid.place_chunk({1, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    grid.register_column({1, 0}, {0});
    const int32 units = grid.world_units_per_voxel();
    grid.set_voxel({side * units, 2 * units, 3 * units}, voxels::gray[8]);

    const grid_voxels field{grid};
    CHECK(field.cell_units() == static_cast<float32>(units));

    physics::voxel_block block;
    REQUIRE(block.load(field, {.low = {side - 2, 0, 0}, .high = {side + 1, 3, 4}}));
    for (int32 y = 0; y <= 3; ++y) {
        for (int32 z = 0; z <= 4; ++z) {
            for (int32 x = side - 2; x <= side + 1; ++x) {
                INFO(x << " " << y << " " << z);
                CHECK(block.is_solid({x, y, z}) == !grid.get_voxel({x * units, y * units, z * units}).is_empty());
                CHECK(field.solid_at({x, y, z}) == block.is_solid({x, y, z}));
            }
        }
    }
    CHECK(block.is_solid({side, 2, 3}));
    CHECK(block.is_solid({side - 1, 0, 0}));
    CHECK_FALSE(block.is_solid({side - 1, 1, 0}));

    CHECK_FALSE(block.load(field, {.low = {side * 2 - 1, 0, 0}, .high = {side * 2, 0, 0}}));
    CHECK_FALSE(field.solid_at({side * 2, 0, 0}));
}
