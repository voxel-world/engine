#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;

using namespace vw;

namespace {

constexpr int32 side = 64;

auto solid_cube() -> content::model_draft {
    auto draft = content::model_draft::create({side, side, side}).value();
    REQUIRE(draft.fill({color_ids::gray[8]}));
    return draft;
}

}  // namespace

TEST_CASE(
    "the page table says what a volume is made of", "[model]"
) {
    auto m = content::model_draft::create({side, side, side}).value();
    REQUIRE(content::scan_fill(m.read()) == vw::content::model_fill::air);

    REQUIRE(m.fill({color_ids::gray[8]}));
    REQUIRE(content::scan_fill(m.read()) == vw::content::model_fill::solid);

    REQUIRE(m.set_voxel({3, 3, 3}, {color_ids::air}));
    REQUIRE(content::scan_fill(m.read()) == vw::content::model_fill::mixed);

    REQUIRE(m.set_voxel({3, 3, 3}, {color_ids::gray[8]}));
    REQUIRE(m.compact_pages() == 1);
    REQUIRE(content::scan_fill(m.read()) == vw::content::model_fill::solid);
}

TEST_CASE(
    "six solid neighbours leave nothing to draw", "[model]"
) {
    content::model_store store;
    auto owner = store.create_dynamic(solid_cube()).value();
    content::chunk_volume center{owner.handle()};
    auto neighbor = solid_cube();

    REQUIRE_FALSE(center.boundaries_are_solid());

    constexpr auto last_face = spatial::cube::face::neg_z;

    for (const spatial::cube::face face : spatial::cube::faces) {
        if (face != last_face) {
            center.set_boundary_slice(face, neighbor.read());
        }
    }
    REQUIRE_FALSE(center.boundaries_are_solid());

    center.set_boundary_slice(last_face, neighbor.read());
    REQUIRE(center.boundaries_are_solid());

    REQUIRE(neighbor.set_voxel({0, 10, 10}, {}));
    center.set_boundary_slice(spatial::cube::face::pos_x, neighbor.read());
    REQUIRE_FALSE(center.boundaries_are_solid());

    REQUIRE(neighbor.set_voxel({side - 2, 10, 10}, {}));
    center.set_boundary_slice(spatial::cube::face::neg_x, neighbor.read());
    center.set_boundary_slice(spatial::cube::face::pos_x, solid_cube().read());
    REQUIRE(center.boundaries_are_solid());

    center.release_boundary();
    REQUIRE_FALSE(center.boundaries_are_solid());
    REQUIRE_FALSE(center.has_boundary_slice(spatial::cube::face::pos_x));
}

TEST_CASE(
    "a face plane comes out of the page table", "[model]"
) {
    auto m = content::model_draft::create({side, side, side}).value();
    vw::content::face_occupancy face;

    REQUIRE(content::extract_face(m.read(), spatial::cube::face::pos_x, face));
    REQUIRE(std::ranges::all_of(face.rows, [](uint64 row) -> bool { return row == 0; }));

    REQUIRE(m.fill({color_ids::gray[8]}));
    REQUIRE(content::extract_face(m.read(), spatial::cube::face::pos_x, face));
    REQUIRE(std::ranges::all_of(face.rows, [](uint64 row) -> bool { return row == ~uint64{0}; }));

    REQUIRE(m.set_voxel({side - 1, 5, 9}, {color_ids::air}));
    REQUIRE(m.set_voxel({side - 2, 7, 9}, {color_ids::air}));

    REQUIRE(content::extract_face(m.read(), spatial::cube::face::pos_x, face));
    REQUIRE_FALSE(face.test(5, 9));
    REQUIRE(face.test(7, 9));

    for (const spatial::cube::face direction : spatial::cube::faces) {
        if (direction == spatial::cube::face::pos_x) {
            continue;
        }
        INFO("face " << static_cast<int32>(direction));
        REQUIRE(content::extract_face(m.read(), direction, face));
        REQUIRE(std::ranges::all_of(face.rows, [](uint64 row) -> bool {
            return row == ~uint64{0};
        }));
    }

    auto small = content::model_draft::create({32, 32, 32}).value();
    REQUIRE_FALSE(content::extract_face(small.read(), spatial::cube::face::pos_x, face));
}
