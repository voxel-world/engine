module;
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

module vw.core;
import std;

import :model.materials;

using namespace vw;

namespace {

constexpr int32 side = 64;

template <typename Value>
auto marked(
    uint8 raw
) -> Value {
    return std::bit_cast<Value>(raw);
}

}  // namespace

TEMPLATE_TEST_CASE(
    "a layer holds nothing until a value is set and folds back when it leaves",
    "[model][layer]",
    material_id,
    voxel_state
) {
    vw::content::voxel_layer<TestType> layer{8};

    REQUIRE(layer.blank());
    REQUIRE(layer.get(3, 100) == TestType{});
    REQUIRE(layer.whole_page(3) == TestType{});

    layer.set(3, 100, TestType{});
    REQUIRE(layer.blank());

    layer.set(3, 100, marked<TestType>(7));
    REQUIRE_FALSE(layer.blank());
    REQUIRE(layer.get(3, 100) == marked<TestType>(7));
    REQUIRE(layer.get(3, 101) == TestType{});
    REQUIRE(layer.get(4, 100) == TestType{});
    REQUIRE_FALSE(layer.whole_page(3).has_value());
    REQUIRE(layer.whole_page(4) == TestType{});

    layer.set(3, 100, TestType{});
    layer.fold();
    REQUIRE(layer.blank());
}

TEMPLATE_TEST_CASE(
    "a page of one value is a single number", "[model][layer]", material_id, voxel_state
) {
    vw::content::voxel_layer<TestType> layer{8};

    layer.fill_page(5, marked<TestType>(9));
    REQUIRE(layer.whole_page(5) == marked<TestType>(9));
    REQUIRE(layer.get(5, 0) == marked<TestType>(9));
    REQUIRE(layer.get(5, 511) == marked<TestType>(9));

    layer.set(5, 17, marked<TestType>(2));
    REQUIRE_FALSE(layer.whole_page(5).has_value());
    REQUIRE(layer.get(5, 17) == marked<TestType>(2));
    REQUIRE(layer.get(5, 18) == marked<TestType>(9));

    layer.set(5, 17, marked<TestType>(9));
    layer.fold();
    REQUIRE(layer.whole_page(5) == marked<TestType>(9));

    layer.fill(TestType{});
    REQUIRE(layer.blank());
}

TEST_CASE(
    "a state sticks to an occupied voxel and never to air", "[model][state]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({3, 4, 5}, color_ids::gray[8]).value();

    m->set_state({3, 4, 5}, voxel_state{9}).value();
    REQUIRE(m->read().state_at({3, 4, 5}) == voxel_state{9});

    m->set_state({10, 10, 10}, voxel_state{9}).value();
    REQUIRE(m->read().state_at({10, 10, 10}) == voxel_state{});
    REQUIRE_FALSE(m->read().page_at({0, 0, 0}).states.is_uniform());
    REQUIRE(m->read().page_at({7, 7, 7}).states.uniform == voxel_state{});
}

TEST_CASE(
    "clearing or replacing a voxel drops its state, rewriting it as it was keeps it",
    "[model][state]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    m->set_voxel({3, 4, 5}, color_ids::gray[8]).value();
    m->set_voxel({4, 4, 5}, color_ids::gray[8]).value();
    m->set_voxel({5, 4, 5}, color_ids::gray[8]).value();
    m->set_voxel({6, 4, 5}, voxel{color_ids::gray[8], material_ids::wood}).value();
    for (int32 x = 3; x <= 6; ++x) {
        m->set_state({x, 4, 5}, voxel_state{9}).value();
    }

    m->set_voxel({3, 4, 5}, color_ids::air).value();
    m->set_voxel({4, 4, 5}, color_ids::gray[9]).value();
    m->set_voxel({5, 4, 5}, color_ids::gray[8]).value();
    m->set_voxel({6, 4, 5}, voxel{color_ids::gray[8], material_ids::glow}).value();

    REQUIRE(m->read().state_at({3, 4, 5}) == voxel_state{});
    REQUIRE(m->read().state_at({4, 4, 5}) == voxel_state{});
    REQUIRE(m->read().state_at({5, 4, 5}) == voxel_state{9});
    REQUIRE(m->read().state_at({6, 4, 5}) == voxel_state{});
}

TEST_CASE(
    "a clone carries states, a fill drops them", "[model][state]"
) {
    auto source = vw::content::model_draft::create({side, side, side});
    source->set_voxel({3, 4, 5}, color_ids::gray[8]).value();
    source->set_state({3, 4, 5}, voxel_state{9}).value();

    auto copy = vw::content::edited(source->read(), {});
    REQUIRE(copy->read().state_at({3, 4, 5}) == voxel_state{9});

    source->set_state({3, 4, 5}, voxel_state{2}).value();
    REQUIRE(copy->read().state_at({3, 4, 5}) == voxel_state{9});

    copy->fill(color_ids::gray[8]).value();
    REQUIRE(copy->read().state_at({3, 4, 5}) == voxel_state{});
    REQUIRE(copy->read().page_at({0, 0, 0}).states.uniform == voxel_state{});
}

TEST_CASE(
    "a page whose states all match folds on compaction", "[model][state]"
) {
    auto m = vw::content::model_draft::create({side, side, side});
    for (int32 z = 8; z < 16; ++z) {
        for (int32 y = 0; y < 8; ++y) {
            for (int32 x = 16; x < 24; ++x) {
                m->set_voxel({x, y, z}, color_ids::gray[8]).value();
                m->set_state({x, y, z}, voxel_state{4}).value();
            }
        }
    }
    REQUIRE_FALSE(m->read().page_at({2, 0, 1}).states.is_uniform());

    static_cast<void>(m->compact_pages());
    REQUIRE(m->read().page_at({2, 0, 1}).states.uniform == voxel_state{4});
    REQUIRE(m->read().state_at({20, 3, 12}) == voxel_state{4});
}
