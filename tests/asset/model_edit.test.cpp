#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;

using namespace vw;

namespace {

constexpr int32 side = 64;

}  // namespace

TEST_CASE(
    "model transforms and clips preserve units and independent state channels",
    "[model][model_document]"
) {
    asset::model_registry registry;
    asset::model source{registry.get_identity_pool(), registry.get_page_pool(), 4, 3, 2, 16};
    {
        asset::model_writer writer{source};
        writer.set({1, 1, 1}, {voxel{3}, material{4}}).set_state({1, 1, 1}, voxel_state{5});
        writer.set({2, 1, 1}, {voxel{6}, material{7}}).set_state({2, 1, 1}, voxel_state{8});
        writer.set({3, 2, 1}, voxel{10}).set_state({3, 2, 1}, voxel_state{9});
    }
    source.set_pivot({2.0F, 1.0F, 0.0F});
    const auto cut = asset::trimmed(source, registry);
    REQUIRE(cut);
    REQUIRE(cut->world_units_per_voxel() == 16);
    REQUIRE(cut->size() == vec3i{3, 2, 1});
    REQUIRE(cut->get_state({2, 1, 0}) == voxel_state{9});
    REQUIRE(cut->get_material({1, 0, 0}) == material{7});
    const auto mirror =
        asset::reoriented(source, asset::mirrored_orientation(asset::voxel_axis::x), registry);
    REQUIRE(mirror->world_units_per_voxel() == 16);
    REQUIRE(mirror->get_state({2, 1, 1}) == voxel_state{5});
    REQUIRE(mirror->get_matter({1, 1, 1}) == matter{voxel{6}, material{7}});
    REQUIRE(mirror->get_state({0, 2, 1}) == voxel_state{9});
    const auto grown = asset::resized(source, {1, 2, 0}, {0, 0, 1}, registry);
    REQUIRE(grown->world_units_per_voxel() == 16);
    REQUIRE(grown->get_state({4, 4, 1}) == voxel_state{9});
    REQUIRE(grown->get_material({3, 3, 1}) == material{7});
    REQUIRE(grown->pivot() == vec3f{3.0F, 3.0F, 0.0F});
    const auto clip = asset::copied(source, {{0, 0, 0}, {3, 2, 1}});
    REQUIRE(clip.world_units_per_voxel == 16);
    REQUIRE(clip.state_at({3, 2, 1}) == voxel_state{9});
    const auto mirrored_clip =
        asset::reoriented(clip, asset::mirrored_orientation(asset::voxel_axis::x));
    REQUIRE(mirrored_clip.world_units_per_voxel == 16);
    REQUIRE(mirrored_clip.state_at({0, 2, 1}) == voxel_state{9});
    const auto pasted =
        asset::pasted(source, clip, {4, 0, 0}, asset::paste_mode::replace, registry);
    REQUIRE(pasted->world_units_per_voxel() == 16);
    REQUIRE(pasted->size() == vec3i{8, 3, 2});
    REQUIRE(pasted->get_state({7, 2, 1}) == voxel_state{9});
    REQUIRE(pasted->get_matter({6, 1, 1}) == matter{voxel{6}, material{7}});
    const auto kept = asset::pasted(source, clip, {4, 0, 0}, asset::paste_mode::keep_air, registry);
    REQUIRE(kept->size() == vec3i{8, 3, 2});
    REQUIRE(kept->get_state({5, 1, 1}) == voxel_state{5});
    REQUIRE(kept->get_state({3, 2, 1}) == voxel_state{9});
    const auto erased = asset::erased(source, {{1, 1, 1}, {1, 1, 1}}, registry);
    REQUIRE(erased->world_units_per_voxel() == 16);
    REQUIRE(erased->get_state({1, 1, 1}) == voxel_state{});
    REQUIRE(erased->get_state({3, 2, 1}) == voxel_state{9});
    const auto filled = asset::filled(
        source, {{1, 1, 1}, {1, 1, 1}}, voxel{10}, asset::fill_scope::solid_only, registry
    );
    REQUIRE(filled->world_units_per_voxel() == 16);
    REQUIRE(filled->get_state({1, 1, 1}) == voxel_state{});
    REQUIRE(filled->get_material({2, 1, 1}) == material{7});
    const std::array edits{asset::voxel_edit{{1, 1, 1}, voxel{11}}};
    const auto edited = asset::edited(source, edits, registry);
    REQUIRE(edited->world_units_per_voxel() == 16);
    REQUIRE(edited->get_state({1, 1, 1}) == voxel_state{});
    REQUIRE(edited->get_state({3, 2, 1}) == voxel_state{9});
}

TEST_CASE(
    "a writer raises the generation once for the whole scope", "[model]"
) {
    asset::model_identity_pool ids;
    asset::page_pool pages;

    asset::model m{ids, pages, side, side, side};
    const uint32 before = m.get_identity().generation;

    {
        asset::model_writer writer{m};
        for (int32 x = 0; x < 8; ++x) {
            writer.set(x, 0, 0, voxels::gray[8]);
        }
    }

    REQUIRE(m.get_identity().generation == before + 1);
    REQUIRE(m.get_voxel(7, 0, 0) == voxels::gray[8]);
}

TEST_CASE(
    "a writer that wrote nothing leaves the generation alone", "[model]"
) {
    asset::model_identity_pool ids;
    asset::page_pool pages;

    asset::model m{ids, pages, side, side, side};
    const uint32 before = m.get_identity().generation;

    { asset::model_writer writer{m}; }

    REQUIRE(m.get_identity().generation == before);
}

TEST_CASE(
    "a page fill costs one page entry, not a page of voxels", "[model]"
) {
    asset::model_identity_pool ids;
    asset::page_pool pages;

    asset::model m{ids, pages, side, side, side};

    {
        asset::model_writer writer{m};
        writer.fill_page(0, 0, 0, voxels::gray[8]);
    }

    REQUIRE(m.get_page_mode(0, 0, 0) == asset::page_mode::uniform);
    REQUIRE(m.get_voxel(5, 5, 5) == voxels::gray[8]);
    REQUIRE(m.is_empty(8, 0, 0));
}

TEST_CASE(
    "a batch applies in order and raises the generation once", "[model]"
) {
    asset::model_identity_pool ids;
    asset::page_pool pages;

    asset::model m{ids, pages, side, side, side};
    const uint32 before = m.get_identity().generation;

    asset::voxel_batch batch;
    batch.fill_page(vec3i{1, 0, 0}, voxels::gray[8])
        .set(vec3i{8, 0, 0}, voxels::amber[4])
        .set(vec3i{8, 0, 0}, voxels::gray[4]);

    REQUIRE(batch.size() == 3);

    batch.apply_to(m);

    REQUIRE(m.get_identity().generation == before + 1);
    REQUIRE(m.get_voxel(8, 0, 0) == voxels::gray[4]);
    REQUIRE(m.get_voxel(9, 0, 0) == voxels::gray[8]);
}

TEST_CASE(
    "a batch can be applied to more than one model", "[model]"
) {
    asset::model_identity_pool ids;
    asset::page_pool pages;

    asset::model first{ids, pages, side, side, side};
    asset::model second{ids, pages, side, side, side};

    asset::voxel_batch batch;
    batch.set(vec3i{2, 2, 2}, matter{voxels::amber[8], materials::lamp});

    batch.apply_to(first);
    batch.apply_to(second);

    REQUIRE(first.get_matter(2, 2, 2) == matter{voxels::amber[8], materials::lamp});
    REQUIRE(second.get_matter(2, 2, 2) == matter{voxels::amber[8], materials::lamp});

    batch.clear();
    REQUIRE(batch.empty());
}
