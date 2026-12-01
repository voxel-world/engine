#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.sculptor.clipboard;

using namespace vw;

namespace {

constexpr int32 side = 64;

constexpr material_id wood{7};
constexpr material_id leaf{9};

}  // namespace

TEST_CASE(
    "a model without materials answers inert everywhere", "[model][material]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({3, 4, 5}, voxel{color_ids::gray[8], material_id{}}).value();

    REQUIRE(m->read().voxel_at({3, 4, 5}).material == material_id{});
    REQUIRE(m->read().voxel_at({40, 40, 40}).material == material_id{});
    REQUIRE(m->read().page_at({0, 0, 0}).materials.uniform == material_id{});
}

TEST_CASE(
    "a voxel keeps the material it was set with and loses it when cleared", "[model][material]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({3, 4, 5}, voxel{color_ids::amber[4], wood}).value();
    m->set_voxel({4, 4, 5}, voxel{color_ids::amber[4], leaf}).value();
    m->set_voxel({60, 60, 60}, voxel{color_ids::green[3], leaf}).value();

    REQUIRE(m->read().voxel_at({3, 4, 5}).material == wood);
    REQUIRE(m->read().voxel_at({4, 4, 5}).material == leaf);
    REQUIRE(m->read().voxel_at({5, 4, 5}).material == material_id{});
    REQUIRE(m->read().voxel_at({60, 60, 60}).material == leaf);
    REQUIRE_FALSE(m->read().page_at({0, 0, 0}).materials.is_uniform());

    m->set_voxel({4, 4, 5}, voxel{color_ids::air, leaf}).value();
    REQUIRE(m->read().voxel_at({4, 4, 5}).material == material_id{});
}

TEST_CASE(
    "a page of one material folds to a single value and unfolds on a different one",
    "[model][material]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    for (int32 z = 8; z < 16; ++z) {
        for (int32 y = 0; y < 8; ++y) {
            for (int32 x = 16; x < 24; ++x) {
                m->set_voxel({x, y, z}, voxel{color_ids::green[3], leaf}).value();
            }
        }
    }
    REQUIRE_FALSE(m->read().page_at({2, 0, 1}).materials.is_uniform());

    static_cast<void>(m->compact_pages());
    REQUIRE(m->read().page_at({2, 0, 1}).materials.uniform == leaf);
    REQUIRE(m->read().voxel_at({20, 3, 12}).material == leaf);

    m->set_voxel({20, 3, 12}, voxel{color_ids::amber[4], wood}).value();
    REQUIRE_FALSE(m->read().page_at({2, 0, 1}).materials.is_uniform());
    REQUIRE(m->read().voxel_at({20, 3, 12}).material == wood);
    REQUIRE(m->read().voxel_at({21, 3, 12}).material == leaf);
}

TEST_CASE(
    "clearing the last material drops the layer", "[model][material]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({3, 4, 5}, voxel{color_ids::amber[4], wood}).value();
    REQUIRE_FALSE(m->read().page_at({0, 0, 0}).materials.is_uniform());

    m->set_voxel({3, 4, 5}, color_ids::air).value();
    static_cast<void>(m->compact_pages());

    REQUIRE(m->read().page_at({0, 0, 0}).materials.uniform == material_id{});
    REQUIRE(m->read().page_at({7, 7, 7}).materials.uniform == material_id{});
}

TEST_CASE(
    "a clone carries the materials of its source", "[model][material]"
) {
    auto source = vw::content::model_draft::create({side, side, side});
    source->set_voxel({3, 4, 5}, voxel{color_ids::amber[4], wood}).value();
    source->set_voxel({33, 4, 5}, voxel{color_ids::green[3], leaf}).value();

    auto copy = vw::content::edited(source->read(), {});

    REQUIRE(copy->read().voxel_at({3, 4, 5}).material == wood);
    REQUIRE(copy->read().voxel_at({33, 4, 5}).material == leaf);

    source->set_voxel({3, 4, 5}, voxel{color_ids::amber[4], leaf}).value();
    REQUIRE(copy->read().voxel_at({3, 4, 5}).material == wood);
}

TEST_CASE(
    "rows of a material set name exactly its voxels", "[model][material]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({3, 4, 5}, voxel{color_ids::amber[4], wood}).value();
    m->set_voxel({4, 4, 5}, voxel{color_ids::green[3], leaf}).value();
    m->set_voxel({63, 63, 63}, voxel{color_ids::green[3], leaf}).value();

    material_set wanted;
    wanted.set(leaf.value);

    vw::content::voxel_occupancy rows;
    REQUIRE(vw::content::build_rows_of(m->read(), rows, wanted));

    REQUIRE(rows.test(4, 4, 5));
    REQUIRE(rows.test(63, 63, 63));
    REQUIRE_FALSE(rows.test(3, 4, 5));
    REQUIRE(((rows.zrow(4, 4) >> 5) & 1U) == 1);
    REQUIRE(((rows.zrow(4, 3) >> 5) & 1U) == 0);

    vw::content::face_occupancy plane;
    vw::content::face_occupancy held;
    REQUIRE(vw::content::extract_face(m->read(), spatial::cube::face::pos_x, plane, wanted, held));
    REQUIRE(plane.test(63, 63));
    REQUIRE(held.test(63, 63));
}

namespace {

constexpr voxel trunk{color_ids::amber[4], material_ids::wood};
constexpr voxel crown{color_ids::green[3], material_ids::leaves};
constexpr voxel ember{color_ids::red[8], material_ids::fire};

auto small_tree() -> vw::content::model_draft {
    auto tree = vw::content::model_draft::create(vec3i{6, 8, 6});
    tree->set_voxel(vec3i{2, 1, 2}, trunk).value();
    tree->set_voxel(vec3i{2, 2, 2}, trunk).value();
    tree->set_voxel(vec3i{2, 3, 2}, crown).value();
    tree->set_voxel(vec3i{3, 3, 2}, crown).value();
    tree->set_voxel(vec3i{2, 3, 3}, color_ids::gray[8]).value();
    return std::move(*tree);
}

}  // namespace

TEST_CASE(
    "a voxel set without a material is inert", "[model][material]"
) {
    auto volume = vw::content::model_draft::create(vec3i{4, 4, 4});
    volume->set_voxel(vec3i{1, 1, 1}, crown).value();
    volume->set_voxel(vec3i{1, 1, 1}, color_ids::green[3]).value();

    REQUIRE(volume->read().voxel_at({1, 1, 1}) == voxel{color_ids::green[3], material_ids::inert});
}

TEST_CASE(
    "draft voxel and page writes carry the material into the volume", "[model][material]"
) {
    auto volume = vw::content::model_draft::create(vec3i{16, 16, 16});
    REQUIRE(volume->set_voxel({1, 2, 3}, ember));
    REQUIRE(volume->fill_page({1, 0, 0}, crown));
    REQUIRE(volume->set_voxel({4, 4, 4}, trunk));
    REQUIRE(volume->fill_page({0, 1, 1}, ember));

    REQUIRE(volume->read().voxel_at({1, 2, 3}) == ember);
    REQUIRE(volume->read().voxel_at({8, 0, 0}) == crown);
    REQUIRE(volume->read().voxel_at({15, 7, 7}) == crown);
    REQUIRE(volume->read().page_at({1, 0, 0}).materials.uniform == material_ids::leaves);
    REQUIRE(volume->read().voxel_at({4, 4, 4}) == trunk);
    REQUIRE(volume->read().voxel_at({3, 12, 12}) == ember);
}

TEST_CASE(
    "filling a whole model sets one material everywhere", "[model][material]"
) {
    auto volume = vw::content::model_draft::create(vec3i{16, 8, 8});
    volume->fill(crown).value();
    REQUIRE(volume->read().voxel_at({0, 0, 0}) == crown);
    REQUIRE(volume->read().voxel_at({15, 7, 7}) == crown);

    volume->fill(color_ids::air).value();
    REQUIRE(volume->read().voxel_at({3, 3, 3}) == voxel{});
    REQUIRE(volume->read().page_at({0, 0, 0}).materials.uniform == material_ids::inert);
}

TEST_CASE(
    "trimming, turning and resizing keep each voxel's material", "[model][material]"
) {
    const auto tree = small_tree();

    const auto tight = vw::content::trimmed(tree.read());
    REQUIRE(tight);
    REQUIRE(tight->read().size() == vec3i{2, 3, 2});
    REQUIRE(tight->read().voxel_at({0, 0, 0}) == trunk);
    REQUIRE(tight->read().voxel_at({0, 2, 0}) == crown);
    REQUIRE(tight->read().voxel_at({1, 2, 0}) == crown);
    REQUIRE(tight->read().voxel_at({0, 2, 1}) == voxel{color_ids::gray[8]});

    const auto mirrored = vw::content::reoriented(
        tree.read(), vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    REQUIRE(mirrored->read().voxel_at({3, 1, 2}) == trunk);
    REQUIRE(mirrored->read().voxel_at({2, 3, 2}) == crown);
    REQUIRE(mirrored->read().voxel_at({3, 3, 3}) == voxel{color_ids::gray[8]});

    const auto grown = vw::content::resized(tree.read(), vec3i{1, 0, 2}, vec3i{0, 0, 0});
    REQUIRE(grown->read().size() == vec3i{7, 8, 8});
    REQUIRE(grown->read().voxel_at({3, 1, 4}) == trunk);
    REQUIRE(grown->read().voxel_at({4, 3, 4}) == crown);
}

TEST_CASE(
    "erasing and editing leave the materials of untouched voxels alone", "[model][material]"
) {
    const auto tree = small_tree();

    const auto topped = vw::sculptor::erased(
        tree.read(), vw::content::voxel_bounds{.min = vec3i{0, 3, 0}, .max = vec3i{5, 7, 5}}
    );
    REQUIRE(topped->read().voxel_at({2, 1, 2}) == trunk);
    REQUIRE(topped->read().voxel_at({2, 2, 2}) == trunk);
    REQUIRE(topped->read().voxel_at({2, 3, 2}) == voxel{});

    const std::array edits{
        vw::content::voxel_edit{.position = vec3i{0, 0, 0}, .value = ember},
        vw::content::voxel_edit{.position = vec3i{2, 2, 2}, .value = color_ids::air},
    };
    const auto changed = vw::content::edited(tree.read(), edits);
    REQUIRE(changed->read().voxel_at({0, 0, 0}) == ember);
    REQUIRE(changed->read().voxel_at({2, 2, 2}) == voxel{});
    REQUIRE(changed->read().voxel_at({2, 1, 2}) == trunk);
    REQUIRE(changed->read().voxel_at({3, 3, 2}) == crown);
}

TEST_CASE(
    "repainting solid voxels keeps their material, filling every cell replaces it",
    "[model][material]"
) {
    const auto tree = small_tree();

    const vw::content::voxel_bounds everything{.min = vec3i{0, 0, 0}, .max = vec3i{5, 7, 5}};

    const auto repainted = vw::sculptor::filled(
        tree.read(), everything, color_ids::blue[5], vw::sculptor::fill_scope::solid_only
    );
    REQUIRE(repainted->read().voxel_at({2, 1, 2}) == voxel{color_ids::blue[5], material_ids::wood});
    REQUIRE(
        repainted->read().voxel_at({3, 3, 2}) == voxel{color_ids::blue[5], material_ids::leaves}
    );
    REQUIRE(
        repainted->read().voxel_at({2, 3, 3}) == voxel{color_ids::blue[5], material_ids::inert}
    );
    REQUIRE(repainted->read().voxel_at({0, 0, 0}) == voxel{});

    const auto flooded =
        vw::sculptor::filled(tree.read(), everything, ember, vw::sculptor::fill_scope::every_cell);
    REQUIRE(flooded->read().voxel_at({2, 1, 2}) == ember);
    REQUIRE(flooded->read().voxel_at({0, 0, 0}) == ember);
}

TEST_CASE(
    "a clip copied from a volume pastes its materials back", "[model][material]"
) {
    const auto tree = small_tree();

    const auto clip = vw::sculptor::copied(
        tree.read(), vw::content::voxel_bounds{.min = vec3i{2, 1, 2}, .max = vec3i{3, 3, 3}}
    );
    REQUIRE(clip.size == vec3i{2, 3, 2});
    REQUIRE(clip.at(vec3i{0, 0, 0}) == trunk);
    REQUIRE(clip.at(vec3i{1, 2, 0}) == crown);
    REQUIRE(clip.at(vec3i{1, 0, 0}) == voxel{});

    const auto turned = vw::sculptor::reoriented(
        clip, vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    REQUIRE(turned.at(vec3i{1, 0, 0}) == trunk);
    REQUIRE(turned.at(vec3i{0, 2, 0}) == crown);

    auto target = vw::content::model_draft::create(vec3i{6, 8, 6});
    target->set_voxel(vec3i{0, 0, 0}, ember).value();

    const auto result = vw::sculptor::pasted(
        target->read(), clip, vec3i{1, 0, 1}, vw::sculptor::paste_mode::keep_air
    );
    REQUIRE(result->read().voxel_at({1, 0, 1}) == trunk);
    REQUIRE(result->read().voxel_at({1, 1, 1}) == trunk);
    REQUIRE(result->read().voxel_at({2, 2, 1}) == crown);
    REQUIRE(result->read().voxel_at({1, 2, 2}) == voxel{color_ids::gray[8]});
    REQUIRE(result->read().voxel_at({0, 0, 0}) == ember);
}

TEST_CASE(
    "a voxel keeps two independent byte identifiers", "[model][material][layout]"
) {
    static_assert(sizeof(color_id) == 1);
    static_assert(sizeof(material_id) == 1);
    static_assert(sizeof(voxel) == 2);
    const voxel cell{color_id{128}, material_id{231}};
    const auto bytes = std::bit_cast<std::array<uint8, 2>>(cell);
    CHECK(bytes[0] == 128);
    CHECK(bytes[1] == 231);
    CHECK_FALSE(cell.is_empty());
    CHECK(voxel{color_id{}, material_id{231}}.is_empty());
}
