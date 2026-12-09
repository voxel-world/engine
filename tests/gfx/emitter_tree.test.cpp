#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

namespace {

constexpr int32 side = gfx::emitter_chunk_side;

constexpr material_id rock{1};
constexpr material_id lamp{4};
constexpr material_id ember{5};

auto emission_table() -> material_levels {
    material_levels emission{};
    emission[lamp.value]  = light_range_max;
    emission[ember.value] = light_range_max / 2;
    return emission;
}

auto lamp_voxel() -> voxel {
    return voxel{color_ids::amber[8], lamp};
}

auto rock_voxel() -> voxel {
    return voxel{color_ids::red[8], rock};
}

auto all_pages() -> gfx::emitter_page_mask {
    gfx::emitter_page_mask pages;
    pages.set();
    return pages;
}

auto built_tree(
    vw::content::model_draft& m, const gfx::emitter_neighbours& beside = {}
) -> gfx::emitter_tree {
    gfx::emitter_tree tree;
    static_cast<void>(tree.rebuild(m.read(), emission_table(), beside, all_pages()));
    return tree;
}

auto page_of(
    vec3i cell
) -> uint32 {
    return gfx::emitter_page_index(cell / gfx::emitter_page_side);
}

}  // namespace

TEST_CASE(
    "a torch is one cluster on every level", "[lights][emitters]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({10, 20, 30}, lamp_voxel()).value();

    const gfx::emitter_tree tree = built_tree(*m);

    for (uint32 level = 0; level < gfx::emitter_level_count; ++level) {
        CHECK(tree.count(level) == 1);
    }

    const gfx::emitter_cluster& page = tree.level(0)[page_of({10, 20, 30})];
    CHECK(page.low == vec3i{10, 20, 30});
    CHECK(page.high == vec3i{11, 21, 31});
    CHECK(page.voxels == 1);
    CHECK(page.faces == 6);
    CHECK(page.brightest == light_range_max);
    for (const float32 power : page.power) {
        CHECK(power == Approx(1.0F));
    }
    CHECK(page.total_power() == Approx(6.0F));

    const std::span<const uint32> faces = tree.faces(page_of({10, 20, 30}));
    REQUIRE(faces.size() == 6);
    for (const uint32 packed : faces) {
        const gfx::emitter_face face = gfx::unpack_emitter_face(packed);
        CHECK(face.cell == vec3i{10, 20, 30});
        CHECK(face.level == light_range_max);
        CHECK(gfx::pack_emitter_face(face) == packed);
    }
    CHECK(tree.face_count() == 6);

    CHECK(tree.level(gfx::emitter_level_count - 1)[0] == page);
}

TEST_CASE(
    "a checkered chunk gives a cluster per page", "[lights][emitters]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    for (int32 z = 0; z < side; ++z) {
        for (int32 y = 0; y < side; ++y) {
            for (int32 x = 0; x < side; ++x) {
                if (((x + y + z) & 1) == 0) {
                    m->set_voxel({x, y, z}, lamp_voxel()).value();
                }
            }
        }
    }

    const gfx::emitter_tree tree = built_tree(*m);

    CHECK(tree.count(0) == 512);
    CHECK(tree.count(1) == 64);
    CHECK(tree.count(2) == 8);
    CHECK(tree.count(3) == 1);

    const gfx::emitter_cluster& page = tree.level(0)[gfx::emitter_page_index({3, 5, 7})];
    CHECK(page.voxels == 256);
    CHECK(page.low == vec3i{24, 40, 56});
    CHECK(page.high == vec3i{32, 48, 64});
    CHECK(page.faces == 256 * 6);

    const gfx::emitter_cluster& chunk = tree.level(3)[0];
    CHECK(chunk.voxels == (side * side * side) / 2);
    CHECK(chunk.low == vec3i{0, 0, 0});
    CHECK(chunk.high == vec3i{side, side, side});
}

TEST_CASE(
    "power adds up by direction with the emission level", "[lights][emitters]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({0, 0, 0}, lamp_voxel()).value();
    m->set_voxel({4, 0, 0}, voxel{color_ids::amber[8], ember}).value();

    const gfx::emitter_cluster& page = built_tree(*m).level(0)[0];
    CHECK(page.voxels == 2);
    CHECK(page.faces == 12);
    CHECK(page.brightest == light_range_max);
    for (const float32 power : page.power) {
        CHECK(power == Approx(1.5F));
    }
    CHECK(page.low == vec3i{0, 0, 0});
    CHECK(page.high == vec3i{5, 1, 1});
}

TEST_CASE(
    "a buried emitter adds no light", "[lights][emitters]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    for (int32 z = 9; z <= 11; ++z) {
        for (int32 y = 9; y <= 11; ++y) {
            for (int32 x = 9; x <= 11; ++x) {
                m->set_voxel({x, y, z}, rock_voxel()).value();
            }
        }
    }
    m->set_voxel({10, 10, 10}, lamp_voxel()).value();

    CHECK(built_tree(*m).count(0) == 0);
}

TEST_CASE(
    "a neighbour chunk can close the last open face", "[lights][emitters]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    const vec3i at{side - 1, 30, 30};
    for (const spatial::cube::face face : spatial::cube::faces) {
        const vec3i next = at + spatial::cube::normal_offset(face);
        if (next.x < side) {
            m->set_voxel(next, rock_voxel()).value();
        }
    }
    m->set_voxel(at, lamp_voxel()).value();

    CHECK(built_tree(*m).count(0) == 1);

    vw::content::face_occupancy across;
    const spatial::cube::face east = spatial::cube::face::pos_x;
    const vec2i on_plane           = spatial::cube::project_onto_face_plane(east, at);
    across.set(on_plane.x, on_plane.y);

    gfx::emitter_neighbours beside{};
    beside[east] = &across;
    CHECK(built_tree(*m, beside).count(0) == 0);
}

TEST_CASE(
    "an edit marks its page and the pages beside it", "[lights][emitters]"
) {
    vw::content::model_store store;
    auto draft = vw::content::model_draft::create({side, side, side});
    REQUIRE(draft);
    draft->set_voxel({10, 20, 30}, lamp_voxel()).value();
    auto owner = store.create_dynamic(std::move(*draft));
    REQUIRE(owner);

    auto before = owner->handle().snapshot();
    REQUIRE(before);
    CHECK(gfx::emitter_changed_pages(before->read(), before->read()).none());

    auto edit = owner->edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({50, 2, 9}, lamp_voxel()));
    REQUIRE(edit->commit());

    auto after = owner->handle().snapshot();
    REQUIRE(after);
    const gfx::emitter_page_mask changed =
        gfx::emitter_changed_pages(before->read(), after->read());

    CHECK(changed.count() == 6);
    CHECK(changed.test(page_of({50, 2, 9})));
    CHECK(changed.test(page_of({42, 2, 9})));
    CHECK(changed.test(page_of({58, 2, 9})));
    CHECK(changed.test(page_of({50, 10, 9})));
    CHECK(changed.test(page_of({50, 2, 1})));
    CHECK(changed.test(page_of({50, 2, 17})));
    CHECK_FALSE(changed.test(page_of({10, 20, 30})));
}

TEST_CASE(
    "rebuilding the changed pages matches a full rebuild", "[lights][emitters]"
) {
    vw::content::model_store store;
    auto draft = vw::content::model_draft::create({side, side, side});
    REQUIRE(draft);
    draft->set_voxel({10, 20, 30}, lamp_voxel()).value();
    draft->set_voxel({50, 2, 9}, lamp_voxel()).value();
    draft->set_voxel({33, 33, 33}, lamp_voxel()).value();
    for (int32 x = 32; x <= 34; ++x) {
        for (int32 y = 32; y <= 34; ++y) {
            draft->set_voxel({x, y, 34}, rock_voxel()).value();
        }
    }
    auto owner = store.create_dynamic(std::move(*draft));
    REQUIRE(owner);

    auto before = owner->handle().snapshot();
    REQUIRE(before);
    gfx::emitter_tree tree;
    static_cast<void>(tree.rebuild(before->read(), emission_table(), {}, all_pages()));
    REQUIRE(tree.count(0) == 3);

    auto edit = owner->edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({50, 2, 9}, voxel{}));
    REQUIRE(edit->set_voxel({40, 60, 1}, lamp_voxel()));
    for (int32 x = 32; x <= 34; ++x) {
        for (int32 y = 32; y <= 34; ++y) {
            if (x != 33 || y != 33) {
                REQUIRE(edit->set_voxel({x, y, 33}, rock_voxel()));
            }
        }
    }
    REQUIRE(edit->set_voxel({33, 33, 32}, rock_voxel()));
    REQUIRE(edit->commit());

    auto after = owner->handle().snapshot();
    REQUIRE(after);
    const gfx::emitter_page_mask changed =
        gfx::emitter_changed_pages(before->read(), after->read());
    const uint32 scanned = tree.rebuild(after->read(), emission_table(), {}, changed);
    CHECK(scanned == changed.count());
    CHECK(scanned < gfx::emitter_page_count / 4);

    gfx::emitter_tree fresh;
    static_cast<void>(fresh.rebuild(after->read(), emission_table(), {}, all_pages()));
    for (uint32 level = 0; level < gfx::emitter_level_count; ++level) {
        CHECK(tree.count(level) == fresh.count(level));
        CHECK(std::ranges::equal(tree.level(level), fresh.level(level)));
    }
    CHECK(tree.count(0) == 2);
}

TEST_CASE(
    "the border pages are the shell of the chunk", "[lights][emitters]"
) {
    const gfx::emitter_page_mask& border = gfx::emitter_border_pages();
    CHECK(border.count() == 512 - 216);
    CHECK(border.test(gfx::emitter_page_index({0, 3, 3})));
    CHECK(border.test(gfx::emitter_page_index({7, 7, 7})));
    CHECK_FALSE(border.test(gfx::emitter_page_index({1, 1, 6})));
}

TEST_CASE(
    "a lamp set flush into a wall emits only through its open face", "[lights][emitters]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    for (int32 y = 10; y < 13; ++y) {
        for (int32 z = 10; z < 13; ++z) {
            for (int32 x = 8; x < 11; ++x) {
                m->set_voxel({x, y, z}, rock_voxel()).value();
            }
        }
    }
    m->set_voxel({10, 11, 11}, lamp_voxel()).value();

    const gfx::emitter_tree tree     = built_tree(*m);
    const gfx::emitter_cluster& page = tree.level(0)[page_of({10, 11, 11})];
    CHECK(page.faces == 1);
    CHECK(page.power[static_cast<std::size_t>(spatial::cube::face::pos_x)] == Approx(1.0F));
    CHECK(page.total_power() == Approx(1.0F));

    const std::span<const uint32> faces = tree.faces(page_of({10, 11, 11}));
    REQUIRE(faces.size() == 1);
    CHECK(gfx::unpack_emitter_face(faces[0]).facing == spatial::cube::face::pos_x);
}
