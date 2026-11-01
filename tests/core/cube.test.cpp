#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;
namespace cube = vw::spatial::cube;

static_assert(std::to_underlying(cube::face::pos_x) == 0);
static_assert(std::to_underlying(cube::face::neg_x) == 1);
static_assert(std::to_underlying(cube::face::pos_y) == 2);
static_assert(std::to_underlying(cube::face::neg_y) == 3);
static_assert(std::to_underlying(cube::face::pos_z) == 4);
static_assert(std::to_underlying(cube::face::neg_z) == 5);
static_assert(cube::normal_axis(cube::face::pos_x) == cube::axis::x);
static_assert(cube::normal_axis(cube::face::neg_y) == cube::axis::y);
static_assert(cube::normal_axis(cube::face::pos_z) == cube::axis::z);

TEST_CASE(
    "cube faces preserve coordinates and opposite directions", "[cube]"
) {
    const vec3i point{3, 7, 11};
    uint8 mask = 0;
    cube::per_face<int32> values;
    for (const cube::face face : cube::faces) {
        const int32 axis = cube::axis_index(cube::normal_axis(face));
        REQUIRE(cube::opposite(cube::opposite(face)) == face);
        REQUIRE(cube::normal_offset(face) + cube::normal_offset(cube::opposite(face)) == vec3i{});
        REQUIRE(cube::normal_offset(face)[axis] == (cube::is_positive(face) ? 1 : -1));
        REQUIRE(cube::boundary_coordinate(face, 16) == (cube::is_positive(face) ? 15 : 0));
        const auto plane = cube::project_onto_face_plane(face, point);
        REQUIRE(cube::lift_off_face_plane(face, plane, point[axis]) == point);
        REQUIRE((mask & cube::face_mask(face)) == 0);
        mask |= cube::face_mask(face);
        values[face] = static_cast<int32>(std::to_underlying(face));
    }
    REQUIRE(mask == cube::all_faces_mask);
    for (const cube::face face : cube::faces) {
        REQUIRE(values[face] == std::to_underlying(face));
    }
}

TEST_CASE(
    "cube neighbor offsets partition the surrounding cells", "[cube]"
) {
    REQUIRE(cube::face_offsets.size() == 6);
    REQUIRE(cube::edge_offsets.size() == 12);
    REQUIRE(cube::corner_offsets.size() == 8);
    REQUIRE(cube::neighbor_offsets.size() == 26);
    for (const vec3i offset : cube::neighbor_offsets) {
        REQUIRE(offset != vec3i{});
        REQUIRE(std::ranges::count(cube::neighbor_offsets, offset) == 1);
        REQUIRE(std::ranges::contains(cube::neighbor_offsets, -offset));
        const int32 axes = static_cast<int32>(offset.x != 0) + static_cast<int32>(offset.y != 0) +
            static_cast<int32>(offset.z != 0);
        REQUIRE(std::ranges::contains(cube::face_offsets, offset) == (axes == 1));
        REQUIRE(std::ranges::contains(cube::edge_offsets, offset) == (axes == 2));
        REQUIRE(std::ranges::contains(cube::corner_offsets, offset) == (axes == 3));
    }
}
