#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr int32 side = 8;

auto fill_block(
    vw::content::model_draft& m, vec3i from, vec3i to
) -> void {
    for (int32 x = from.x; x <= to.x; ++x) {
        for (int32 y = from.y; y <= to.y; ++y) {
            for (int32 z = from.z; z <= to.z; ++z) {
                m.set_voxel({x, y, z}, color_ids::gray[8]).value();
            }
        }
    }
}

}  // namespace

TEST_CASE(
    "occupied bounds cover the voxels and nothing else", "[trim]"
) {
    auto m = vw::content::model_draft::create(vec3i{side, side, side});
    fill_block(*m, {2, 3, 1}, {4, 3, 5});

    const auto bounds = vw::content::occupied_bounds(m->read());

    REQUIRE(bounds.has_value());
    REQUIRE(bounds->min == vec3i{2, 3, 1});
    REQUIRE(bounds->max == vec3i{4, 3, 5});
    REQUIRE(bounds->size() == vec3i{3, 1, 5});
}

TEST_CASE(
    "an empty model has no occupied bounds", "[trim]"
) {
    auto m = vw::content::model_draft::create(vec3i{side, side, side});

    REQUIRE(!vw::content::occupied_bounds(m->read()).has_value());
}

TEST_CASE(
    "trim cuts the empty rim down to the voxels", "[trim]"
) {
    auto m = vw::content::model_draft::create(vec3i{side, side, side});
    fill_block(*m, {2, 2, 2}, {4, 4, 4});

    const auto cut = vw::content::trimmed(m->read());

    REQUIRE(cut);
    REQUIRE(cut->read().size() == vec3i{3, 3, 3});
    REQUIRE(cut->read().voxel_at({0, 0, 0}).color == color_ids::gray[8]);
    REQUIRE(cut->read().voxel_at({2, 2, 2}).color == color_ids::gray[8]);
}

TEST_CASE(
    "trim moves the pivot by what it cut", "[trim]"
) {
    auto m = vw::content::model_draft::create(vec3i{side, side, side});
    fill_block(*m, {2, 2, 2}, {4, 4, 4});
    m->set_pivot(vec3f{3.5f, 2.f, 4.f}).value();

    const auto cut = vw::content::trimmed(m->read());

    REQUIRE(cut);
    REQUIRE(cut->read().pivot() == vec3f{1.5f, 0.f, 2.f});
}

TEST_CASE(
    "trim keeps the voxels of the source", "[trim]"
) {
    auto m = vw::content::model_draft::create(vec3i{side, side, side});
    m->set_voxel({1, 1, 1}, color_ids::gray[14]).value();

    const auto cut = vw::content::trimmed(m->read());

    REQUIRE(cut);
    REQUIRE(cut->read().voxel_at({0, 0, 0}).color == color_ids::gray[14]);
    REQUIRE(cut->read().size() == vec3i{1, 1, 1});
}

TEST_CASE(
    "trim refuses a model that already fits its voxels", "[trim]"
) {
    auto m = vw::content::model_draft::create(vec3i{side, side, side});
    fill_block(*m, {0, 0, 0}, {side - 1, side - 1, side - 1});

    REQUIRE_FALSE(vw::content::trimmed(m->read()));
}

TEST_CASE(
    "trim refuses an empty model", "[trim]"
) {
    auto m = vw::content::model_draft::create(vec3i{side, side, side});

    REQUIRE_FALSE(vw::content::trimmed(m->read()));
}
