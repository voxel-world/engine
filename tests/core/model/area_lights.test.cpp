#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;
using vw::content::area_light;
using vw::content::emitter_surface;

namespace {

constexpr int32 side = 64;

constexpr material_id glow{3};
constexpr material_id lamp{4};
constexpr material_id fire{5};

auto emission_of_lamps() -> material_levels {
    material_levels emission{};
    emission[lamp.value] = 14;
    emission[fire.value] = 15;
    return emission;
}

auto fill_box(
    vw::content::model_draft& m, vec3i low, vec3i high, voxel value
) -> void {
    for (int32 z = low.z; z <= high.z; ++z) {
        for (int32 y = low.y; y <= high.y; ++y) {
            for (int32 x = low.x; x <= high.x; ++x) {
                m.set_voxel({x, y, z}, value).value();
            }
        }
    }
}

auto lights_of(
    vw::content::model_draft& m,
    uint32 limit                                   = vw::content::area_light_limit,
    const emitter_surface::neighbour_faces& beside = {}
) -> std::vector<area_light> {
    emitter_surface surface;
    surface.from_voxels(m.read(), emission_of_lamps(), beside);

    std::vector<area_light> found;
    static_cast<void>(vw::content::merge_area_lights(surface, limit, found));
    return found;
}

constexpr auto face_bit(
    spatial::cube::face face
) -> uint8 {
    return static_cast<uint8>(1U << std::to_underlying(face));
}

}  // namespace

TEST_CASE(
    "a lone torch is one box open on every side", "[model][area_lights]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({10, 20, 30}, voxel{color_ids::amber[8], lamp}).value();

    const auto found = lights_of(*m);

    REQUIRE(found.size() == 1);
    CHECK(found[0].low == vec3i{10, 20, 30});
    CHECK(found[0].size == vec3i{1, 1, 1});
    CHECK(found[0].level == 14);
    CHECK(found[0].color == color_ids::amber[8]);
    CHECK(found[0].open_faces == spatial::cube::all_faces_mask);
    CHECK_FALSE(found[0].coarse);
}

TEST_CASE(
    "glow without emission lights nothing", "[model][area_lights]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    fill_box(*m, {4, 4, 4}, {8, 8, 8}, voxel{color_ids::blue[8], glow});

    CHECK(lights_of(*m).empty());
}

TEST_CASE(
    "a pool of lava gives its shell, not its depth", "[model][area_lights]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    fill_box(*m, {0, 0, 0}, {63, 31, 63}, voxel{color_ids::gray[6]});
    fill_box(*m, {16, 24, 16}, {23, 31, 23}, voxel{color_ids::red[8], fire});

    const auto found = lights_of(*m);

    uint32 voxels = 0;
    for (const area_light& light : found) {
        voxels += light.voxels;
        CHECK(light.low.y + light.size.y - 1 == 31);
        CHECK((light.open_faces & face_bit(spatial::cube::face::pos_y)) != 0);
    }
    CHECK(voxels == 64);
    CHECK(found.size() == 1);
    CHECK(found[0].size == vec3i{8, 1, 8});
}

TEST_CASE(
    "a buried lamp gives no light", "[model][area_lights]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    fill_box(*m, {0, 0, 0}, {20, 20, 20}, voxel{color_ids::gray[6]});
    m->set_voxel({10, 10, 10}, voxel{color_ids::amber[8], lamp}).value();

    CHECK(lights_of(*m).empty());
}

TEST_CASE(
    "colour and level split a row of emitters", "[model][area_lights]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    fill_box(*m, {0, 5, 5}, {3, 5, 5}, voxel{color_ids::amber[8], lamp});
    fill_box(*m, {4, 5, 5}, {5, 5, 5}, voxel{color_ids::blue[8], lamp});
    fill_box(*m, {6, 5, 5}, {9, 5, 5}, voxel{color_ids::blue[8], fire});

    auto found = lights_of(*m);
    std::ranges::sort(found, {}, [](const area_light& light) { return light.low.x; });

    REQUIRE(found.size() == 3);
    CHECK(found[0].size == vec3i{4, 1, 1});
    CHECK(found[1].size == vec3i{2, 1, 1});
    CHECK(found[1].color == color_ids::blue[8]);
    CHECK(found[1].level == 14);
    CHECK(found[2].size == vec3i{4, 1, 1});
    CHECK(found[2].level == 15);
}

TEST_CASE(
    "boxes cover every exposed emitter exactly once", "[model][area_lights]"
) {
    auto m        = vw::content::model_draft::create({side, side, side});
    uint32 placed = 0;
    for (int32 i = 0; i < 300; ++i) {
        const vec3i at{(i * 7) % side, (i * 13) % side, (i * 29) % side};
        if (m->read().voxel_at(at).is_empty()) {
            ++placed;
        }
        m->set_voxel(at, voxel{i % 3 == 0 ? color_ids::red[8] : color_ids::amber[8], lamp}).value();
    }

    const auto found = lights_of(*m);

    std::set<std::tuple<int32, int32, int32>> covered;
    for (const area_light& light : found) {
        for (int32 z = 0; z < light.size.z; ++z) {
            for (int32 y = 0; y < light.size.y; ++y) {
                for (int32 x = 0; x < light.size.x; ++x) {
                    const auto [_, fresh] =
                        covered.insert({light.low.x + x, light.low.y + y, light.low.z + z});
                    CHECK(fresh);
                }
            }
        }
    }
    CHECK(covered.size() == placed);
}

TEST_CASE(
    "a neighbour chunk closes the face it covers", "[model][area_lights]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    fill_box(*m, {0, 0, 0}, {63, 63, 63}, voxel{color_ids::gray[6]});
    m->set_voxel({30, 30, 63}, voxel{color_ids::amber[8], lamp}).value();

    CHECK(lights_of(*m).size() == 1);

    vw::content::face_occupancy wall;
    for (int32 b = 0; b < side; ++b) {
        for (int32 a = 0; a < side; ++a) {
            wall.set(a, b);
        }
    }
    emitter_surface::neighbour_faces beside{};
    beside[spatial::cube::face::pos_z] = &wall;

    CHECK(lights_of(*m, vw::content::area_light_limit, beside).empty());
}

TEST_CASE(
    "past the limit the lightest boxes fold into coarse blocks", "[model][area_lights]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    for (int32 z = 0; z < side; z += 2) {
        for (int32 x = 0; x < side; x += 2) {
            m->set_voxel({x, 10, z}, voxel{color_ids::amber[8], lamp}).value();
        }
    }
    fill_box(*m, {0, 40, 0}, {15, 40, 15}, voxel{color_ids::red[8], fire});

    emitter_surface surface;
    surface.from_voxels(m->read(), emission_of_lamps(), {});
    std::vector<area_light> found;
    const auto overflow = vw::content::merge_area_lights(surface, 128, found);

    CHECK(found.size() <= 128);
    CHECK(overflow.boxes > 0);
    CHECK(overflow.coarse > 0);
    CHECK(found.front().size == vec3i{16, 1, 16});
    CHECK_FALSE(found.front().coarse);

    uint32 voxels = 0;
    for (const area_light& light : found) {
        voxels += light.voxels;
    }
    CHECK(voxels == (32 * 32) + 256);
}

TEST_CASE(
    "a cleared surface forgets its emitters", "[model][area_lights]"
) {
    emitter_surface surface;
    surface.put({1, 2, 3}, color_ids::amber[8], 14, spatial::cube::all_faces_mask);
    surface.put({4, 5, 6}, color_ids::amber[8], 0, spatial::cube::all_faces_mask);
    surface.put({7, 8, 9}, color_ids::amber[8], 14, 0);

    CHECK(surface.cells().size() == 1);
    surface.clear();
    CHECK(surface.empty());
    CHECK(surface.key_at(emitter_surface::index_of(1, 2, 3)) == 0);
}
