#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;

using namespace vw;

namespace {

constexpr int32 side = 64;

auto solid_cube(
    vw::content::model_identity_pool& ids, vw::content::page_pool& pages
) -> std::unique_ptr<vw::content::model> {
    auto m = std::make_unique<vw::content::model>(ids, pages, side, side, side);
    m->fill(color_ids::gray[8]);
    return m;
}

}  // namespace

TEST_CASE(
    "the page table says what a volume is made of", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    REQUIRE(m.scan_fill() == vw::content::model_fill::air);

    m.fill(color_ids::gray[8]);
    REQUIRE(m.scan_fill() == vw::content::model_fill::solid);

    m.set_voxel(3, 3, 3, color_ids::air);
    REQUIRE(m.scan_fill() == vw::content::model_fill::mixed);

    m.set_voxel(3, 3, 3, color_ids::gray[8]);
    REQUIRE(m.compact_pages() == 1);
    REQUIRE(m.scan_fill() == vw::content::model_fill::solid);
}

TEST_CASE(
    "six solid neighbours leave nothing to draw", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    auto voxels = std::make_shared<vw::content::model>(ids, pages, side, side, side);
    voxels->fill(color_ids::gray[8]);
    vw::content::chunk_volume center{voxels};

    spatial::cube::per_face<std::unique_ptr<vw::content::model>> neighbors;
    for (auto& n : neighbors) {
        n = solid_cube(ids, pages);
    }

    REQUIRE_FALSE(center.boundaries_are_solid());

    constexpr auto last_face = spatial::cube::face::neg_z;

    for (const spatial::cube::face face : spatial::cube::faces) {
        if (face != last_face) {
            center.set_boundary_slice(face, *neighbors[face]);
        }
    }
    REQUIRE_FALSE(center.boundaries_are_solid());

    center.set_boundary_slice(last_face, *neighbors[last_face]);
    REQUIRE(center.boundaries_are_solid());

    neighbors[spatial::cube::face::pos_x]->set_voxel(0, 10, 10, color_ids::air);
    center.set_boundary_slice(spatial::cube::face::pos_x, *neighbors[spatial::cube::face::pos_x]);
    REQUIRE_FALSE(center.boundaries_are_solid());

    neighbors[spatial::cube::face::neg_x]->set_voxel(side - 2, 10, 10, color_ids::air);
    center.set_boundary_slice(spatial::cube::face::neg_x, *neighbors[spatial::cube::face::neg_x]);
    center.set_boundary_slice(spatial::cube::face::pos_x, *solid_cube(ids, pages));
    REQUIRE(center.boundaries_are_solid());

    center.release_boundary();
    REQUIRE_FALSE(center.boundaries_are_solid());
    REQUIRE_FALSE(center.has_boundary_slice(spatial::cube::face::pos_x));
}

TEST_CASE(
    "a face plane comes out of the page table", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    vw::content::face_occupancy face;

    REQUIRE(m.extract_face(spatial::cube::face::pos_x, face));
    REQUIRE(std::ranges::all_of(face.rows, [](uint64 row) -> bool { return row == 0; }));

    m.fill(color_ids::gray[8]);
    REQUIRE(m.extract_face(spatial::cube::face::pos_x, face));
    REQUIRE(std::ranges::all_of(face.rows, [](uint64 row) -> bool { return row == ~uint64{0}; }));

    m.set_voxel(side - 1, 5, 9, color_ids::air);
    m.set_voxel(side - 2, 7, 9, color_ids::air);

    REQUIRE(m.extract_face(spatial::cube::face::pos_x, face));
    REQUIRE_FALSE(face.test(5, 9));
    REQUIRE(face.test(7, 9));

    for (const spatial::cube::face direction : spatial::cube::faces) {
        if (direction == spatial::cube::face::pos_x) {
            continue;
        }
        INFO("face " << static_cast<int32>(direction));
        REQUIRE(m.extract_face(direction, face));
        REQUIRE(std::ranges::all_of(face.rows, [](uint64 row) -> bool {
            return row == ~uint64{0};
        }));
    }

    vw::content::model small{ids, pages, 32, 32, 32};
    REQUIRE_FALSE(small.extract_face(spatial::cube::face::pos_x, face));
}
