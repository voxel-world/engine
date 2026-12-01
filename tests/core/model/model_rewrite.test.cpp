#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr vec3i block_size{6, 5, 4};

auto make_block() -> vw::content::model_draft {
    auto m = vw::content::model_draft::create(block_size);
    m->set_voxel({1, 1, 1}, color_ids::gray[8]).value();
    m->set_voxel({2, 1, 1}, color_ids::gray[14]).value();
    m->set_voxel({2, 2, 1}, color_ids::gray[4]).value();
    m->set_voxel({5, 4, 3}, color_ids::gray[18]).value();

    m->set_pivot(vec3f{3.f, 2.5f, 2.f}).value();
    return std::move(*m);
}

auto solid_count(
    vw::content::model_view m
) -> int32 {
    int32 count     = 0;
    const auto size = m.size();
    for (int32 x = 0; x < size.x; ++x) {
        for (int32 y = 0; y < size.y; ++y) {
            for (int32 z = 0; z < size.z; ++z) {
                count += m.voxel_at({x, y, z}).is_empty() ? 0 : 1;
            }
        }
    }
    return count;
}

}  // namespace

TEST_CASE(
    "a position is inside a volume only within its size", "[rewrite]"
) {
    CHECK(vw::content::contains(block_size, vec3i{0, 0, 0}));
    CHECK(vw::content::contains(block_size, vec3i{5, 4, 3}));
    CHECK_FALSE(vw::content::contains(block_size, vec3i{6, 0, 0}));
    CHECK_FALSE(vw::content::contains(block_size, vec3i{0, 5, 0}));
    CHECK_FALSE(vw::content::contains(block_size, vec3i{0, 0, 4}));
    CHECK_FALSE(vw::content::contains(block_size, vec3i{-1, 0, 0}));
}

TEST_CASE(
    "edits set, repaint and erase voxels in a new volume", "[rewrite]"
) {
    const auto source = make_block();

    const std::array edits{
        vw::content::voxel_edit{.position = {0, 0, 0}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {1, 1, 1}, .value = color_ids::gray[16]},
        vw::content::voxel_edit{.position = {2, 2, 1}, .value = color_id{}},
    };

    const auto result = vw::content::edited(source.read(), edits);

    REQUIRE(result);
    CHECK(result->read().size() == block_size);
    CHECK(result->read().pivot() == source.read().pivot());
    CHECK(result->read().voxel_at({0, 0, 0}).color == color_ids::gray[2]);
    CHECK(result->read().voxel_at({1, 1, 1}).color == color_ids::gray[16]);
    CHECK(result->read().voxel_at({2, 2, 1}).is_empty());
    CHECK(result->read().voxel_at({2, 1, 1}).color == color_ids::gray[14]);
    CHECK(result->read().voxel_at({5, 4, 3}).color == color_ids::gray[18]);
    CHECK(solid_count(result->read()) == 4);
}

TEST_CASE(
    "edits leave the source volume as it was", "[rewrite]"
) {
    const auto source = make_block();

    const std::array edits{vw::content::voxel_edit{.position = {1, 1, 1}, .value = color_id{}}};
    const auto result = vw::content::edited(source.read(), edits);

    REQUIRE(result);
    CHECK(result->read().voxel_at({1, 1, 1}).is_empty());
    CHECK(source.read().voxel_at({1, 1, 1}).color == color_ids::gray[8]);
    CHECK(solid_count(source.read()) == 4);
}

TEST_CASE(
    "a later edit of one cell wins over an earlier one", "[rewrite]"
) {
    const auto source = make_block();

    const std::array edits{
        vw::content::voxel_edit{.position = {3, 3, 3}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {3, 3, 3}, .value = color_ids::gray[10]},
    };

    const auto result = vw::content::edited(source.read(), edits);

    CHECK(result->read().voxel_at({3, 3, 3}).color == color_ids::gray[10]);
}

TEST_CASE(
    "an edit outside the volume is dropped", "[rewrite]"
) {
    const auto source = make_block();

    const std::array edits{
        vw::content::voxel_edit{.position = {6, 0, 0}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {0, -1, 0}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {0, 0, 40}, .value = color_ids::gray[2]},
    };

    const auto result = vw::content::edited(source.read(), edits);

    CHECK(solid_count(result->read()) == 4);
}

TEST_CASE(
    "growing at the low side shifts the voxels and the pivot with them", "[rewrite]"
) {
    const auto source = make_block();

    const auto result = vw::content::resized(source.read(), vec3i{2, 0, 1}, vec3i{0, 3, 0});

    REQUIRE(result);
    CHECK(result->read().size() == vec3i{8, 8, 5});
    CHECK(result->read().pivot() == vec3f{5.f, 2.5f, 3.f});
    CHECK(result->read().voxel_at({3, 1, 2}).color == color_ids::gray[8]);
    CHECK(result->read().voxel_at({4, 1, 2}).color == color_ids::gray[14]);
    CHECK(result->read().voxel_at({4, 2, 2}).color == color_ids::gray[4]);
    CHECK(result->read().voxel_at({7, 4, 4}).color == color_ids::gray[18]);
    CHECK(solid_count(result->read()) == 4);
}

TEST_CASE(
    "growing at the high side leaves every voxel where it was", "[rewrite]"
) {
    const auto source = make_block();

    const auto result = vw::content::resized(source.read(), vec3i{0, 0, 0}, vec3i{4, 4, 4});

    REQUIRE(result);
    CHECK(result->read().size() == vec3i{10, 9, 8});
    CHECK(result->read().pivot() == source.read().pivot());
    CHECK(result->read().voxel_at({1, 1, 1}).color == color_ids::gray[8]);
    CHECK(result->read().voxel_at({5, 4, 3}).color == color_ids::gray[18]);
    CHECK(solid_count(result->read()) == 4);
}

TEST_CASE(
    "shrinking cuts off the voxels that no longer fit", "[rewrite]"
) {
    const auto source = make_block();

    const auto result = vw::content::resized(source.read(), vec3i{-1, -1, -1}, vec3i{-2, -1, -1});

    REQUIRE(result);
    CHECK(result->read().size() == vec3i{3, 3, 2});
    CHECK(result->read().pivot() == vec3f{2.f, 1.5f, 1.f});
    CHECK(result->read().voxel_at({0, 0, 0}).color == color_ids::gray[8]);
    CHECK(result->read().voxel_at({1, 0, 0}).color == color_ids::gray[14]);
    CHECK(result->read().voxel_at({1, 1, 0}).color == color_ids::gray[4]);
    CHECK(solid_count(result->read()) == 3);
}

TEST_CASE(
    "a volume cannot be resized to nothing", "[rewrite]"
) {
    const auto source = make_block();

    CHECK_FALSE(vw::content::resized(source.read(), vec3i{-6, 0, 0}, vec3i{0, 0, 0}));
    CHECK_FALSE(vw::content::resized(source.read(), vec3i{0, -2, 0}, vec3i{0, -3, 0}));
    CHECK_FALSE(vw::content::resized(source.read(), vec3i{0, 0, -5}, vec3i{0, 0, 0}));
}

TEST_CASE(
    "resizing by nothing gives an equal volume", "[rewrite]"
) {
    const auto source = make_block();

    const auto result = vw::content::resized(source.read(), vec3i{0, 0, 0}, vec3i{0, 0, 0});

    REQUIRE(result);
    CHECK(result->read().size() == block_size);
    CHECK(result->read().pivot() == source.read().pivot());
    CHECK(solid_count(result->read()) == 4);
}
