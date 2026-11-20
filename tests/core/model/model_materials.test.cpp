#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr int32 side = 64;

constexpr material_id wood{7};
constexpr material_id leaf{9};

}  // namespace

TEST_CASE(
    "a model without materials answers inert everywhere", "[model][material]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    m.set_voxel(3, 4, 5, color_ids::gray[8], material_id{});

    REQUIRE(m.get_material(3, 4, 5) == material_id{});
    REQUIRE(m.get_material(40, 40, 40) == material_id{});
    REQUIRE(m.get_page_material(0, 0, 0) == material_id{});
}

TEST_CASE(
    "a voxel keeps the material it was set with and loses it when cleared", "[model][material]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    m.set_voxel(3, 4, 5, color_ids::amber[4], wood);
    m.set_voxel(4, 4, 5, color_ids::amber[4], leaf);
    m.set_voxel(60, 60, 60, color_ids::green[3], leaf);

    REQUIRE(m.get_material(3, 4, 5) == wood);
    REQUIRE(m.get_material(4, 4, 5) == leaf);
    REQUIRE(m.get_material(5, 4, 5) == material_id{});
    REQUIRE(m.get_material(60, 60, 60) == leaf);
    REQUIRE_FALSE(m.get_page_material(0, 0, 0).has_value());

    m.set_voxel(4, 4, 5, color_ids::air, leaf);
    REQUIRE(m.get_material(4, 4, 5) == material_id{});
}

TEST_CASE(
    "a page of one material folds to a single value and unfolds on a different one",
    "[model][material]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    for (int32 z = 8; z < 16; ++z) {
        for (int32 y = 0; y < 8; ++y) {
            for (int32 x = 16; x < 24; ++x) {
                m.set_voxel(x, y, z, color_ids::green[3], leaf);
            }
        }
    }
    REQUIRE_FALSE(m.get_page_material(2, 0, 1).has_value());

    static_cast<void>(m.compact_pages());
    REQUIRE(m.get_page_material(2, 0, 1) == leaf);
    REQUIRE(m.get_material(20, 3, 12) == leaf);

    m.set_voxel(20, 3, 12, color_ids::amber[4], wood);
    REQUIRE_FALSE(m.get_page_material(2, 0, 1).has_value());
    REQUIRE(m.get_material(20, 3, 12) == wood);
    REQUIRE(m.get_material(21, 3, 12) == leaf);
}

TEST_CASE(
    "clearing the last material drops the layer", "[model][material]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    m.set_voxel(3, 4, 5, color_ids::amber[4], wood);
    REQUIRE_FALSE(m.get_page_material(0, 0, 0).has_value());

    m.set_voxel(3, 4, 5, color_ids::air);
    static_cast<void>(m.compact_pages());

    REQUIRE(m.get_page_material(0, 0, 0) == material_id{});
    REQUIRE(m.get_page_material(7, 7, 7) == material_id{});
}

TEST_CASE(
    "a clone carries the materials of its source", "[model][material]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model source{ids, pages, side, side, side};
    source.set_voxel(3, 4, 5, color_ids::amber[4], wood);
    source.set_voxel(33, 4, 5, color_ids::green[3], leaf);

    vw::content::model copy{ids, pages, side, side, side};
    copy.clone_pages_from(source);

    REQUIRE(copy.get_material(3, 4, 5) == wood);
    REQUIRE(copy.get_material(33, 4, 5) == leaf);

    source.set_voxel(3, 4, 5, color_ids::amber[4], leaf);
    REQUIRE(copy.get_material(3, 4, 5) == wood);
}

TEST_CASE(
    "rows of a material set name exactly its voxels", "[model][material]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    m.set_voxel(3, 4, 5, color_ids::amber[4], wood);
    m.set_voxel(4, 4, 5, color_ids::green[3], leaf);
    m.set_voxel(63, 63, 63, color_ids::green[3], leaf);

    material_set wanted;
    wanted.set(leaf.value);

    vw::content::voxel_occupancy rows;
    REQUIRE(m.build_rows_of(rows, wanted));

    REQUIRE(rows.test(4, 4, 5));
    REQUIRE(rows.test(63, 63, 63));
    REQUIRE_FALSE(rows.test(3, 4, 5));
    REQUIRE(((rows.zrow(4, 4) >> 5) & 1U) == 1);
    REQUIRE(((rows.zrow(4, 3) >> 5) & 1U) == 0);

    vw::content::face_occupancy plane;
    vw::content::face_occupancy held;
    REQUIRE(m.extract_face(spatial::cube::face::pos_x, plane, wanted, held));
    REQUIRE(plane.test(63, 63));
    REQUIRE(held.test(63, 63));
}

namespace {

constexpr voxel trunk{color_ids::amber[4], material_ids::wood};
constexpr voxel crown{color_ids::green[3], material_ids::leaves};
constexpr voxel ember{color_ids::red[8], material_ids::fire};

auto small_tree(
    vw::content::model_registry& registry
) -> std::shared_ptr<vw::content::model> {
    auto tree = registry.create_unnamed(vec3i{6, 8, 6});
    tree->set_voxel(vec3i{2, 1, 2}, trunk);
    tree->set_voxel(vec3i{2, 2, 2}, trunk);
    tree->set_voxel(vec3i{2, 3, 2}, crown);
    tree->set_voxel(vec3i{3, 3, 2}, crown);
    tree->set_voxel(vec3i{2, 3, 3}, color_ids::gray[8]);
    return tree;
}

}  // namespace

TEST_CASE(
    "a voxel set without a material is inert", "[model][material]"
) {
    vw::content::model_registry registry;

    auto volume = registry.create_unnamed(vec3i{4, 4, 4});
    volume->set_voxel(vec3i{1, 1, 1}, crown);
    volume->set_voxel(vec3i{1, 1, 1}, color_ids::green[3]);

    REQUIRE(volume->get_voxel(1, 1, 1) == voxel{color_ids::green[3], material_ids::inert});
}

TEST_CASE(
    "a writer and a batch carry the material into the volume", "[model][material]"
) {
    vw::content::model_registry registry;

    auto volume = registry.create_unnamed(vec3i{16, 16, 16});
    {
        vw::content::model_writer writer{*volume};
        writer.set(1, 2, 3, ember);
        writer.fill_page(1, 0, 0, crown);
    }

    vw::content::voxel_batch batch;
    batch.set(vec3i{4, 4, 4}, trunk);
    batch.fill_page(vec3i{0, 1, 1}, ember);
    batch.apply_to(*volume);

    REQUIRE(volume->get_voxel(1, 2, 3) == ember);
    REQUIRE(volume->get_voxel(8, 0, 0) == crown);
    REQUIRE(volume->get_voxel(15, 7, 7) == crown);
    REQUIRE(volume->get_page_material(1, 0, 0) == material_ids::leaves);
    REQUIRE(volume->get_voxel(4, 4, 4) == trunk);
    REQUIRE(volume->get_voxel(3, 12, 12) == ember);
}

TEST_CASE(
    "filling a whole model sets one material everywhere", "[model][material]"
) {
    vw::content::model_registry registry;

    auto volume = registry.create_unnamed(vec3i{16, 8, 8});
    volume->fill(crown);
    REQUIRE(volume->get_voxel(0, 0, 0) == crown);
    REQUIRE(volume->get_voxel(15, 7, 7) == crown);

    volume->fill(color_ids::air);
    REQUIRE(volume->get_voxel(3, 3, 3) == voxel{});
    REQUIRE(volume->get_page_material(0, 0, 0) == material_ids::inert);
}

TEST_CASE(
    "trimming, turning and resizing keep each voxel's material", "[model][material]"
) {
    vw::content::model_registry registry;
    const auto tree = small_tree(registry);

    const auto tight = vw::content::trimmed(*tree, registry);
    REQUIRE(tight != nullptr);
    REQUIRE(tight->size() == vec3i{2, 3, 2});
    REQUIRE(tight->get_voxel(0, 0, 0) == trunk);
    REQUIRE(tight->get_voxel(0, 2, 0) == crown);
    REQUIRE(tight->get_voxel(1, 2, 0) == crown);
    REQUIRE(tight->get_voxel(0, 2, 1) == voxel{color_ids::gray[8]});

    const auto mirrored = vw::content::reoriented(
        *tree, vw::content::mirrored_orientation(vw::content::voxel_axis::x), registry
    );
    REQUIRE(mirrored->get_voxel(3, 1, 2) == trunk);
    REQUIRE(mirrored->get_voxel(2, 3, 2) == crown);
    REQUIRE(mirrored->get_voxel(3, 3, 3) == voxel{color_ids::gray[8]});

    const auto grown = vw::content::resized(*tree, vec3i{1, 0, 2}, vec3i{0, 0, 0}, registry);
    REQUIRE(grown->size() == vec3i{7, 8, 8});
    REQUIRE(grown->get_voxel(3, 1, 4) == trunk);
    REQUIRE(grown->get_voxel(4, 3, 4) == crown);
}

TEST_CASE(
    "erasing and editing leave the materials of untouched voxels alone", "[model][material]"
) {
    vw::content::model_registry registry;
    const auto tree = small_tree(registry);

    const auto topped = vw::content::erased(
        *tree, vw::content::voxel_bounds{.min = vec3i{0, 3, 0}, .max = vec3i{5, 7, 5}}, registry
    );
    REQUIRE(topped->get_voxel(2, 1, 2) == trunk);
    REQUIRE(topped->get_voxel(2, 2, 2) == trunk);
    REQUIRE(topped->get_voxel(2, 3, 2) == voxel{});

    const std::array edits{
        vw::content::voxel_edit{.position = vec3i{0, 0, 0}, .value = ember},
        vw::content::voxel_edit{.position = vec3i{2, 2, 2}, .value = color_ids::air},
    };
    const auto changed = vw::content::edited(*tree, edits, registry);
    REQUIRE(changed->get_voxel(0, 0, 0) == ember);
    REQUIRE(changed->get_voxel(2, 2, 2) == voxel{});
    REQUIRE(changed->get_voxel(2, 1, 2) == trunk);
    REQUIRE(changed->get_voxel(3, 3, 2) == crown);
}

TEST_CASE(
    "repainting solid voxels keeps their material, filling every cell replaces it",
    "[model][material]"
) {
    vw::content::model_registry registry;
    const auto tree = small_tree(registry);

    const vw::content::voxel_bounds everything{.min = vec3i{0, 0, 0}, .max = vec3i{5, 7, 5}};

    const auto repainted = vw::content::filled(
        *tree, everything, color_ids::blue[5], vw::content::fill_scope::solid_only, registry
    );
    REQUIRE(repainted->get_voxel(2, 1, 2) == voxel{color_ids::blue[5], material_ids::wood});
    REQUIRE(repainted->get_voxel(3, 3, 2) == voxel{color_ids::blue[5], material_ids::leaves});
    REQUIRE(repainted->get_voxel(2, 3, 3) == voxel{color_ids::blue[5], material_ids::inert});
    REQUIRE(repainted->get_voxel(0, 0, 0) == voxel{});

    const auto flooded = vw::content::filled(
        *tree, everything, ember, vw::content::fill_scope::every_cell, registry
    );
    REQUIRE(flooded->get_voxel(2, 1, 2) == ember);
    REQUIRE(flooded->get_voxel(0, 0, 0) == ember);
}

TEST_CASE(
    "a clip copied from a volume pastes its materials back", "[model][material]"
) {
    vw::content::model_registry registry;
    const auto tree = small_tree(registry);

    const auto clip = vw::content::copied(
        *tree, vw::content::voxel_bounds{.min = vec3i{2, 1, 2}, .max = vec3i{3, 3, 3}}
    );
    REQUIRE(clip.size == vec3i{2, 3, 2});
    REQUIRE(clip.at(vec3i{0, 0, 0}) == trunk);
    REQUIRE(clip.at(vec3i{1, 2, 0}) == crown);
    REQUIRE(clip.at(vec3i{1, 0, 0}) == voxel{});

    const auto turned = vw::content::reoriented(
        clip, vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    REQUIRE(turned.at(vec3i{1, 0, 0}) == trunk);
    REQUIRE(turned.at(vec3i{0, 2, 0}) == crown);

    auto target = registry.create_unnamed(vec3i{6, 8, 6});
    target->set_voxel(vec3i{0, 0, 0}, ember);

    const auto result = vw::content::pasted(
        *target, clip, vec3i{1, 0, 1}, vw::content::paste_mode::keep_air, registry
    );
    REQUIRE(result->get_voxel(1, 0, 1) == trunk);
    REQUIRE(result->get_voxel(1, 1, 1) == trunk);
    REQUIRE(result->get_voxel(2, 2, 1) == crown);
    REQUIRE(result->get_voxel(1, 2, 2) == voxel{color_ids::gray[8]});
    REQUIRE(result->get_voxel(0, 0, 0) == ember);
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
