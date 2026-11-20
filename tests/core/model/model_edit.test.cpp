#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr int32 side = 64;

}  // namespace

TEST_CASE(
    "model transforms and clips preserve units and independent state channels",
    "[model][model_document]"
) {
    vw::content::model_registry registry;
    vw::content::model source{registry.get_identity_pool(), registry.get_page_pool(), 4, 3, 2, 16};
    {
        vw::content::model_writer writer{source};
        writer.set({1, 1, 1}, {color_id{3}, material_id{4}}).set_state({1, 1, 1}, voxel_state{5});
        writer.set({2, 1, 1}, {color_id{6}, material_id{7}}).set_state({2, 1, 1}, voxel_state{8});
        writer.set({3, 2, 1}, color_id{10}).set_state({3, 2, 1}, voxel_state{9});
    }
    source.set_pivot({2.0F, 1.0F, 0.0F});
    const auto cut = vw::content::trimmed(source, registry);
    REQUIRE(cut);
    REQUIRE(cut->world_units_per_voxel() == 16);
    REQUIRE(cut->size() == vec3i{3, 2, 1});
    REQUIRE(cut->get_state({2, 1, 0}) == voxel_state{9});
    REQUIRE(cut->get_material({1, 0, 0}) == material_id{7});
    const auto mirror = vw::content::reoriented(
        source, vw::content::mirrored_orientation(vw::content::voxel_axis::x), registry
    );
    REQUIRE(mirror->world_units_per_voxel() == 16);
    REQUIRE(mirror->get_state({2, 1, 1}) == voxel_state{5});
    REQUIRE(mirror->get_voxel({1, 1, 1}) == voxel{color_id{6}, material_id{7}});
    REQUIRE(mirror->get_state({0, 2, 1}) == voxel_state{9});
    const auto grown = vw::content::resized(source, {1, 2, 0}, {0, 0, 1}, registry);
    REQUIRE(grown->world_units_per_voxel() == 16);
    REQUIRE(grown->get_state({4, 4, 1}) == voxel_state{9});
    REQUIRE(grown->get_material({3, 3, 1}) == material_id{7});
    REQUIRE(grown->pivot() == vec3f{3.0F, 3.0F, 0.0F});
    const auto clip = vw::content::copied(source, {{0, 0, 0}, {3, 2, 1}});
    REQUIRE(clip.world_units_per_voxel == 16);
    REQUIRE(clip.state_at({3, 2, 1}) == voxel_state{9});
    const auto mirrored_clip = vw::content::reoriented(
        clip, vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    REQUIRE(mirrored_clip.world_units_per_voxel == 16);
    REQUIRE(mirrored_clip.state_at({0, 2, 1}) == voxel_state{9});
    const auto pasted =
        vw::content::pasted(source, clip, {4, 0, 0}, vw::content::paste_mode::replace, registry);
    REQUIRE(pasted->world_units_per_voxel() == 16);
    REQUIRE(pasted->size() == vec3i{8, 3, 2});
    REQUIRE(pasted->get_state({7, 2, 1}) == voxel_state{9});
    REQUIRE(pasted->get_voxel({6, 1, 1}) == voxel{color_id{6}, material_id{7}});
    const auto kept =
        vw::content::pasted(source, clip, {4, 0, 0}, vw::content::paste_mode::keep_air, registry);
    REQUIRE(kept->size() == vec3i{8, 3, 2});
    REQUIRE(kept->get_state({5, 1, 1}) == voxel_state{5});
    REQUIRE(kept->get_state({3, 2, 1}) == voxel_state{9});
    const auto erased = vw::content::erased(source, {{1, 1, 1}, {1, 1, 1}}, registry);
    REQUIRE(erased->world_units_per_voxel() == 16);
    REQUIRE(erased->get_state({1, 1, 1}) == voxel_state{});
    REQUIRE(erased->get_state({3, 2, 1}) == voxel_state{9});
    const auto filled = vw::content::filled(
        source, {{1, 1, 1}, {1, 1, 1}}, color_id{10}, vw::content::fill_scope::solid_only, registry
    );
    REQUIRE(filled->world_units_per_voxel() == 16);
    REQUIRE(filled->get_state({1, 1, 1}) == voxel_state{});
    REQUIRE(filled->get_material({2, 1, 1}) == material_id{7});
    const std::array edits{vw::content::voxel_edit{{1, 1, 1}, color_id{11}}};
    const auto edited = vw::content::edited(source, edits, registry);
    REQUIRE(edited->world_units_per_voxel() == 16);
    REQUIRE(edited->get_state({1, 1, 1}) == voxel_state{});
    REQUIRE(edited->get_state({3, 2, 1}) == voxel_state{9});
}

TEST_CASE(
    "a writer raises the generation once for the whole scope", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    const uint32 before = m.get_identity().generation;

    {
        vw::content::model_writer writer{m};
        for (int32 x = 0; x < 8; ++x) {
            writer.set(x, 0, 0, color_ids::gray[8]);
        }
    }

    REQUIRE(m.get_identity().generation == before + 1);
    REQUIRE(m.get_color(7, 0, 0) == color_ids::gray[8]);
}

TEST_CASE(
    "a writer that wrote nothing leaves the generation alone", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    const uint32 before = m.get_identity().generation;

    { vw::content::model_writer writer{m}; }

    REQUIRE(m.get_identity().generation == before);
}

TEST_CASE(
    "a page fill costs one page entry, not a page of voxels", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};

    {
        vw::content::model_writer writer{m};
        writer.fill_page(0, 0, 0, color_ids::gray[8]);
    }

    REQUIRE(m.get_page_mode(0, 0, 0) == vw::content::page_mode::uniform);
    REQUIRE(m.get_color(5, 5, 5) == color_ids::gray[8]);
    REQUIRE(m.is_empty(8, 0, 0));
}

TEST_CASE(
    "a batch applies in order and raises the generation once", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model m{ids, pages, side, side, side};
    const uint32 before = m.get_identity().generation;

    vw::content::voxel_batch batch;
    batch.fill_page(vec3i{1, 0, 0}, color_ids::gray[8])
        .set(vec3i{8, 0, 0}, color_ids::amber[4])
        .set(vec3i{8, 0, 0}, color_ids::gray[4]);

    REQUIRE(batch.size() == 3);

    batch.apply_to(m);

    REQUIRE(m.get_identity().generation == before + 1);
    REQUIRE(m.get_color(8, 0, 0) == color_ids::gray[4]);
    REQUIRE(m.get_color(9, 0, 0) == color_ids::gray[8]);
}

TEST_CASE(
    "a batch can be applied to more than one model", "[model]"
) {
    vw::content::model_identity_pool ids;
    vw::content::page_pool pages;

    vw::content::model first{ids, pages, side, side, side};
    vw::content::model second{ids, pages, side, side, side};

    vw::content::voxel_batch batch;
    batch.set(vec3i{2, 2, 2}, voxel{color_ids::amber[8], material_ids::lamp});

    batch.apply_to(first);
    batch.apply_to(second);

    REQUIRE(first.get_voxel(2, 2, 2) == voxel{color_ids::amber[8], material_ids::lamp});
    REQUIRE(second.get_voxel(2, 2, 2) == voxel{color_ids::amber[8], material_ids::lamp});

    batch.clear();
    REQUIRE(batch.empty());
}
