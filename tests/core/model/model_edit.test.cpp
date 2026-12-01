#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.sculptor.clipboard;

using namespace vw;

namespace {

constexpr int32 side = 64;

}  // namespace

TEST_CASE(
    "model transforms and clips preserve units and independent state channels",
    "[model][model_document]"
) {
    auto source = vw::content::model_draft::create({4, 3, 2}, 16);
    REQUIRE(source);
    REQUIRE(source->set_voxel({1, 1, 1}, {color_id{3}, material_id{4}}));
    REQUIRE(source->set_state({1, 1, 1}, voxel_state{5}));
    REQUIRE(source->set_voxel({2, 1, 1}, {color_id{6}, material_id{7}}));
    REQUIRE(source->set_state({2, 1, 1}, voxel_state{8}));
    REQUIRE(source->set_voxel({3, 2, 1}, color_id{10}));
    REQUIRE(source->set_state({3, 2, 1}, voxel_state{9}));
    source->set_pivot({2.0F, 1.0F, 0.0F}).value();
    const auto cut = vw::content::trimmed(source->read());
    REQUIRE(cut);
    REQUIRE(cut->read().world_units_per_voxel() == 16);
    REQUIRE(cut->read().size() == vec3i{3, 2, 1});
    REQUIRE(cut->read().state_at({2, 1, 0}) == voxel_state{9});
    REQUIRE(cut->read().voxel_at({1, 0, 0}).material == material_id{7});
    const auto mirror = vw::content::reoriented(
        source->read(), vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    REQUIRE(mirror->read().world_units_per_voxel() == 16);
    REQUIRE(mirror->read().state_at({2, 1, 1}) == voxel_state{5});
    REQUIRE(mirror->read().voxel_at({1, 1, 1}) == voxel{color_id{6}, material_id{7}});
    REQUIRE(mirror->read().state_at({0, 2, 1}) == voxel_state{9});
    const auto grown = vw::content::resized(source->read(), {1, 2, 0}, {0, 0, 1});
    REQUIRE(grown->read().world_units_per_voxel() == 16);
    REQUIRE(grown->read().state_at({4, 4, 1}) == voxel_state{9});
    REQUIRE(grown->read().voxel_at({3, 3, 1}).material == material_id{7});
    REQUIRE(grown->read().pivot() == vec3f{3.0F, 3.0F, 0.0F});
    const auto clip = vw::sculptor::copied(source->read(), {{0, 0, 0}, {3, 2, 1}});
    REQUIRE(clip.world_units_per_voxel == 16);
    REQUIRE(clip.state_at({3, 2, 1}) == voxel_state{9});
    const auto mirrored_clip = vw::sculptor::reoriented(
        clip, vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    REQUIRE(mirrored_clip.world_units_per_voxel == 16);
    REQUIRE(mirrored_clip.state_at({0, 2, 1}) == voxel_state{9});
    const auto pasted =
        vw::sculptor::pasted(source->read(), clip, {4, 0, 0}, vw::sculptor::paste_mode::replace);
    REQUIRE(pasted->read().world_units_per_voxel() == 16);
    REQUIRE(pasted->read().size() == vec3i{8, 3, 2});
    REQUIRE(pasted->read().state_at({7, 2, 1}) == voxel_state{9});
    REQUIRE(pasted->read().voxel_at({6, 1, 1}) == voxel{color_id{6}, material_id{7}});
    const auto kept =
        vw::sculptor::pasted(source->read(), clip, {4, 0, 0}, vw::sculptor::paste_mode::keep_air);
    REQUIRE(kept->read().size() == vec3i{8, 3, 2});
    REQUIRE(kept->read().state_at({5, 1, 1}) == voxel_state{5});
    REQUIRE(kept->read().state_at({3, 2, 1}) == voxel_state{9});
    const auto erased = vw::sculptor::erased(source->read(), {{1, 1, 1}, {1, 1, 1}});
    REQUIRE(erased->read().world_units_per_voxel() == 16);
    REQUIRE(erased->read().state_at({1, 1, 1}) == voxel_state{});
    REQUIRE(erased->read().state_at({3, 2, 1}) == voxel_state{9});
    const auto filled = vw::sculptor::filled(
        source->read(), {{1, 1, 1}, {1, 1, 1}}, color_id{10}, vw::sculptor::fill_scope::solid_only
    );
    REQUIRE(filled->read().world_units_per_voxel() == 16);
    REQUIRE(filled->read().state_at({1, 1, 1}) == voxel_state{});
    REQUIRE(filled->read().voxel_at({2, 1, 1}).material == material_id{7});
    const std::array edits{vw::content::voxel_edit{{1, 1, 1}, color_id{11}}};
    const auto edited = vw::content::edited(source->read(), edits);
    REQUIRE(edited->read().world_units_per_voxel() == 16);
    REQUIRE(edited->read().state_at({1, 1, 1}) == voxel_state{});
    REQUIRE(edited->read().state_at({3, 2, 1}) == voxel_state{9});
}

TEST_CASE(
    "a model edit publishes ordered writes with one revision", "[model]"
) {
    vw::content::model_store store;
    auto draft = vw::content::model_draft::create({side, side, side});
    auto owner = store.create_dynamic(std::move(*draft));
    REQUIRE(owner);
    const auto model  = owner->handle();
    const auto before = model.read()->revision();
    auto edit         = owner->edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_page({1, 0, 0}, color_ids::gray[8]));
    REQUIRE(edit->read().page_at({1, 0, 0}).colors.is_uniform());
    REQUIRE(edit->set_voxel({8, 0, 0}, color_ids::amber[4]));
    REQUIRE(edit->set_voxel({8, 0, 0}, color_ids::gray[4]));
    REQUIRE(model.read()->voxel_at({8, 0, 0}).is_empty());
    REQUIRE(edit->commit());
    REQUIRE(model.read()->revision() == before + 1);
    REQUIRE(model.read()->voxel_at({8, 0, 0}) == color_ids::gray[4]);
    REQUIRE(model.read()->voxel_at({9, 0, 0}) == color_ids::gray[8]);
}

TEST_CASE(
    "discarding an edit leaves the published revision alone", "[model]"
) {
    vw::content::model_store store;
    auto owner = store.create_dynamic(*vw::content::model_draft::create({side, side, side}));
    REQUIRE(owner);
    const auto model  = owner->handle();
    const auto before = model.read()->revision();
    {
        auto edit = owner->edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel({0, 0, 0}, color_ids::gray[8]));
    }
    REQUIRE(model.read()->revision() == before);
    REQUIRE(model.read()->voxel_at({0, 0, 0}).is_empty());
}

TEST_CASE(
    "ordered voxel edits can be replayed into independent drafts", "[model]"
) {
    const auto source = vw::content::model_draft::create({side, side, side});
    const std::array edits{
        vw::content::voxel_edit{{2, 2, 2}, {color_ids::amber[8], material_ids::lamp}}
    };
    auto first        = vw::content::edited(source->read(), edits);
    const auto second = vw::content::edited(source->read(), edits);
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(first->read().voxel_at({2, 2, 2}) == edits[0].value);
    REQUIRE(first->set_voxel({2, 2, 2}, {}));
    REQUIRE(second->read().voxel_at({2, 2, 2}) == edits[0].value);
}

TEST_CASE(
    "model transforms reject extents outside the model size limit", "[model]"
) {
    auto source = vw::content::model_draft::create({64, 1, 1});
    REQUIRE(source->fill(color_ids::gray[8]));
    REQUIRE(
        vw::content::resized(source->read(), {}, {1, 0, 0}).error() ==
        vw::content::model_error::invalid_extents
    );
    const auto clip = vw::sculptor::copied(source->read(), {{0, 0, 0}, {0, 0, 0}});
    REQUIRE(
        vw::sculptor::pasted(
            source->read(),
            clip,
            {std::numeric_limits<int32>::min(), 0, 0},
            vw::sculptor::paste_mode::replace
        )
            .error() == vw::content::model_error::invalid_extents
    );
}
