#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.physics;

using namespace vw;

namespace {

struct cell_set final : physics::voxel_field {
    std::set<std::array<int32, 3>> solid_cells;
    physics::cell_box loaded{.low = {-100, -100, -100}, .high = {100, 100, 100}};
    mutable uint32 reads = 0;

    [[nodiscard]] auto cell_units() const -> float32 override {
        return 16.0F;
    }

    [[nodiscard]] auto read(const physics::cell_box& region, std::span<uint8> solid) const -> bool override {
        ++reads;
        if (!loaded.contains(region.low) || !loaded.contains(region.high)) {
            return false;
        }
        for (int32 y = region.low.y; y <= region.high.y; ++y) {
            for (int32 z = region.low.z; z <= region.high.z; ++z) {
                for (int32 x = region.low.x; x <= region.high.x; ++x) {
                    solid[region.index_of({x, y, z})] = solid_cells.contains({x, y, z}) ? 1 : 0;
                }
            }
        }
        return true;
    }
};

}  // namespace

TEST_CASE("a box in world units covers the cells its corners fall into", "[physics][voxels]") {
    const auto cells = physics::cells_under({-1.0F, 0.0F, 15.9F}, {16.0F, 31.9F, 16.0F}, 16.0F);
    CHECK(cells.low == vec3i{-1, 0, 0});
    CHECK(cells.high == vec3i{1, 1, 1});
    CHECK(cells.cell_count() == 12);
    CHECK(physics::cell_box{}.is_empty());
}

TEST_CASE("a block reads its region once and answers which cells are solid", "[physics][voxels]") {
    cell_set field;
    field.solid_cells = {{0, 0, 0}, {2, 1, -1}};
    physics::voxel_block block;
    REQUIRE(block.load(field, {.low = {-1, 0, -1}, .high = {2, 1, 1}}));
    CHECK(field.reads == 1);

    CHECK(block.is_solid({0, 0, 0}));
    CHECK(block.is_solid({2, 1, -1}));
    CHECK_FALSE(block.is_solid({1, 0, 0}));
    CHECK_FALSE(block.is_solid({5, 0, 0}));
}

TEST_CASE("a block reaching into unloaded cells is not loaded and holds nothing solid", "[physics][voxels]") {
    cell_set field;
    field.solid_cells = {{0, 0, 0}};
    field.loaded      = {.low = {0, 0, 0}, .high = {10, 10, 10}};
    physics::voxel_block block;
    CHECK_FALSE(block.load(field, {.low = {-1, 0, 0}, .high = {1, 1, 1}}));
    CHECK_FALSE(block.is_loaded());
    CHECK_FALSE(block.is_solid({0, 0, 0}));
}
