#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.physics;

using namespace vw;
using Catch::Approx;

namespace {

struct cells final : physics::voxel_field {
    std::set<std::array<int32, 3>> solid_cells;
    bool floor = true;

    [[nodiscard]] auto cell_units() const -> float32 override {
        return 16.0F;
    }

    [[nodiscard]] auto read(const physics::cell_box& region, std::span<uint8> solid) const -> bool override {
        for (int32 y = region.low.y; y <= region.high.y; ++y) {
            for (int32 z = region.low.z; z <= region.high.z; ++z) {
                for (int32 x = region.low.x; x <= region.high.x; ++x) {
                    solid[region.index_of({x, y, z})] = (floor && y < 0) || solid_cells.contains({x, y, z}) ? 1 : 0;
                }
            }
        }
        return true;
    }
};

auto contacts_of(const cells& field, const physics::oriented_box& box) -> std::vector<physics::contact_manifold> {
    physics::voxel_block block;
    REQUIRE(block.load(field, physics::voxel_contact_finder::region_for(box, field.cell_units())));
    physics::voxel_contact_finder finder;
    std::vector<physics::contact_manifold> found;
    finder.find(box, block, field.cell_units(), found);
    return found;
}

auto tilted(const vec3f& center, const vec3f& half, float32 degrees_about_z) -> physics::oriented_box {
    const float32 turn = math::radians(degrees_about_z);
    const float32 c    = std::cos(turn);
    const float32 s    = std::sin(turn);
    return {
        .center = center,
        .axes   = {vec3f{c, s, 0.0F}, vec3f{-s, c, 0.0F}, vec3f{0.0F, 0.0F, 1.0F}},
        .half   = half,
    };
}

}  // namespace

// см. docs/architecture/physics.md#физика
TEST_CASE("a box sunk into another touches it at the four corners of its bottom", "[physics][contact]") {
    const physics::oriented_box floor{.center = {0.0F, -5.0F, 0.0F}, .half = {20.0F, 5.0F, 20.0F}};
    const physics::oriented_box crate{.center = {1.0F, 3.5F, 0.0F}, .half = {4.0F, 4.0F, 4.0F}};

    const auto made = physics::box_contact(crate, floor);
    REQUIRE(made);
    CHECK(made->normal.y == Approx(1.0F));
    REQUIRE(made->count == 4);
    for (uint32 index = 0; index < made->count; ++index) {
        CHECK(made->points[index].depth == Approx(0.5F));
        CHECK(std::abs(made->points[index].position.x - 1.0F) == Approx(4.0F));
    }

    const auto mirrored = physics::box_contact(floor, crate);
    REQUIRE(mirrored);
    CHECK(mirrored->normal.y == Approx(-1.0F));
    CHECK(mirrored->count == 4);

    const physics::oriented_box apart{.center = {1.0F, 9.0F, 0.0F}, .half = {4.0F, 4.0F, 4.0F}};
    CHECK_FALSE(physics::box_contact(apart, floor));
}

TEST_CASE("a box tipped onto its edge touches along that edge, not at a single corner", "[physics][contact]") {
    const physics::oriented_box floor{.center = {0.0F, -5.0F, 0.0F}, .half = {20.0F, 5.0F, 20.0F}};
    const float32 reach = 4.0F * std::sqrt(2.0F);
    const auto edge     = tilted({0.0F, reach - 0.3F, 0.0F}, {4.0F, 4.0F, 4.0F}, 45.0F);

    const auto made = physics::box_contact(edge, floor);
    REQUIRE(made);
    CHECK(made->normal.y == Approx(1.0F));
    REQUIRE(made->count == 2);
    CHECK(std::abs(made->points[0].position.z - made->points[1].position.z) == Approx(8.0F));
    CHECK(made->points[0].depth == Approx(0.3F).margin(1.0e-3));
}

TEST_CASE("crossed bars meet edge to edge at one point", "[physics][contact]") {
    const physics::oriented_box along_x{.center = {0.0F, 0.0F, 0.0F}, .half = {10.0F, 1.0F, 1.0F}};
    const float32 c = std::sqrt(0.5F);
    const physics::oriented_box crossing{
        .center = {0.0F, 2.3F, 0.0F},
        .axes   = {vec3f{0.0F, 0.0F, 1.0F}, vec3f{0.0F, c, c}, vec3f{0.0F, -c, c}},
        .half   = {10.0F, 1.0F, 1.0F},
    };
    const auto made = physics::box_contact(crossing, along_x);
    REQUIRE(made);
    CHECK(made->count >= 1);
    CHECK(made->normal.y > 0.7F);
}

TEST_CASE("a box on a floor of many voxels gets one touch with four points", "[physics][contact]") {
    cells field;
    const physics::oriented_box crate{.center = {16.0F, 3.9F, 16.0F}, .half = {10.0F, 4.0F, 6.0F}};
    const auto found = contacts_of(field, crate);
    REQUIRE(found.size() == 1);
    CHECK(found[0].normal.y == Approx(1.0F));
    CHECK(found[0].count == 4);
    CHECK(found[0].deepest() == Approx(0.1F).margin(1.0e-4));

    const physics::oriented_box lifted{.center = {16.0F, 4.1F, 16.0F}, .half = {10.0F, 4.0F, 6.0F}};
    CHECK(contacts_of(field, lifted).empty());
}

TEST_CASE("a box sliding over a voxel seam is not pushed sideways by it", "[physics][contact]") {
    cells field;
    const physics::oriented_box crate{.center = {16.0F, 2.0F, 8.0F}, .half = {4.0F, 4.0F, 4.0F}};
    const auto found = contacts_of(field, crate);
    REQUIRE(found.size() == 1);
    CHECK(found[0].normal.y == Approx(1.0F));
    CHECK(found[0].deepest() == Approx(2.0F));
}

TEST_CASE("a box in a corner of floor and wall touches both, each with its own normal", "[physics][contact]") {
    cells field;
    field.solid_cells = {{1, 0, 0}, {1, 1, 0}};
    const physics::oriented_box crate{.center = {12.5F, 3.9F, 8.0F}, .half = {4.0F, 4.0F, 4.0F}};
    const auto found = contacts_of(field, crate);
    REQUIRE(found.size() == 2);
    const bool floor_first = found[0].normal.y > 0.5F;
    const auto& floor      = found[floor_first ? 0 : 1];
    const auto& wall       = found[floor_first ? 1 : 0];
    CHECK(floor.normal.y == Approx(1.0F));
    CHECK(wall.normal.x == Approx(-1.0F));
    CHECK(wall.deepest() == Approx(0.5F));
    CHECK(wall.key != floor.key);
}

TEST_CASE("a tipped box on the voxel floor touches along its lower edge", "[physics][contact]") {
    cells field;
    const float32 reach = 4.0F * std::sqrt(2.0F);
    const auto edge     = tilted({8.0F, reach - 0.25F, 8.0F}, {4.0F, 4.0F, 4.0F}, 45.0F);
    const auto found    = contacts_of(field, edge);
    REQUIRE(found.size() == 1);
    CHECK(found[0].normal.y == Approx(1.0F));
    CHECK(found[0].count >= 1);
    CHECK(found[0].deepest() == Approx(0.25F).margin(0.01F));
}

TEST_CASE("a resting box keeps the same point keys from step to step", "[physics][contact]") {
    cells field;
    const physics::oriented_box first{.center = {16.0F, 3.9F, 16.0F}, .half = {6.0F, 4.0F, 6.0F}};
    physics::oriented_box nudged = first;
    nudged.center                = first.center + vec3f{0.01F, 0.0F, 0.0F};
    const auto before            = contacts_of(field, first);
    const auto after             = contacts_of(field, nudged);
    REQUIRE(before.size() == 1);
    REQUIRE(after.size() == 1);
    CHECK(before[0].key == after[0].key);
    std::set<uint32> keys;
    for (uint32 index = 0; index < before[0].count; ++index) {
        keys.insert(before[0].points[index].key);
    }
    for (uint32 index = 0; index < after[0].count; ++index) {
        CHECK(keys.contains(after[0].points[index].key));
    }
}

TEST_CASE("the space reports a body's touches with bodies and with voxels together", "[physics][contact]") {
    cells field;
    physics::space bodies;
    const auto low  = bodies.add({.box = {.center = {8.0F, 3.9F, 8.0F}, .half = {4.0F, 4.0F, 4.0F}}, .layer = 1});
    const auto high = bodies.add({.box = {.center = {8.0F, 11.7F, 8.0F}, .half = {4.0F, 4.0F, 4.0F}}, .layer = 1});

    std::vector<physics::body_contact> found;
    bodies.touching(&field, low, 1, found);
    REQUIRE(found.size() == 2);
    const auto on_body = std::ranges::find_if(found, [&](const auto& one) { return one.other == high; });
    REQUIRE(on_body != found.end());
    CHECK(on_body->manifold.normal.y == Approx(-1.0F));
    CHECK(std::ranges::count_if(found, [](const auto& one) { return one.is_voxel(); }) == 1);
}
