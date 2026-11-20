#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr vec3i block_size{6, 5, 4};

auto make_block(
    vw::content::model_registry& registry
) -> std::shared_ptr<vw::content::model> {
    auto m = registry.create_unnamed(block_size);
    {
        vw::content::model_writer writer{*m};
        writer.set(1, 1, 1, color_ids::gray[8]);
        writer.set(2, 1, 1, color_ids::gray[14]);
        writer.set(2, 2, 1, color_ids::gray[4]);
        writer.set(5, 4, 3, color_ids::gray[18]);
    }
    m->set_pivot(vec3f{3.f, 2.5f, 2.f});
    return m;
}

auto solid_count(
    const vw::content::model& m
) -> int32 {
    int32 count     = 0;
    const auto size = m.size();
    for (int32 x = 0; x < size.x; ++x) {
        for (int32 y = 0; y < size.y; ++y) {
            for (int32 z = 0; z < size.z; ++z) {
                count += m.is_empty(x, y, z) ? 0 : 1;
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
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const std::array edits{
        vw::content::voxel_edit{.position = {0, 0, 0}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {1, 1, 1}, .value = color_ids::gray[16]},
        vw::content::voxel_edit{.position = {2, 2, 1}, .value = color_id{}},
    };

    const auto result = vw::content::edited(*source, edits, registry);

    REQUIRE(result != nullptr);
    CHECK(result->size() == block_size);
    CHECK(result->pivot() == source->pivot());
    CHECK(result->get_color(0, 0, 0) == color_ids::gray[2]);
    CHECK(result->get_color(1, 1, 1) == color_ids::gray[16]);
    CHECK(result->is_empty(2, 2, 1));
    CHECK(result->get_color(2, 1, 1) == color_ids::gray[14]);
    CHECK(result->get_color(5, 4, 3) == color_ids::gray[18]);
    CHECK(solid_count(*result) == 4);
}

TEST_CASE(
    "edits leave the source volume as it was", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const std::array edits{vw::content::voxel_edit{.position = {1, 1, 1}, .value = color_id{}}};
    const auto result = vw::content::edited(*source, edits, registry);

    CHECK(result.get() != source.get());
    CHECK(source->get_color(1, 1, 1) == color_ids::gray[8]);
    CHECK(solid_count(*source) == 4);
}

TEST_CASE(
    "a later edit of one cell wins over an earlier one", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const std::array edits{
        vw::content::voxel_edit{.position = {3, 3, 3}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {3, 3, 3}, .value = color_ids::gray[10]},
    };

    const auto result = vw::content::edited(*source, edits, registry);

    CHECK(result->get_color(3, 3, 3) == color_ids::gray[10]);
}

TEST_CASE(
    "an edit outside the volume is dropped", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const std::array edits{
        vw::content::voxel_edit{.position = {6, 0, 0}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {0, -1, 0}, .value = color_ids::gray[2]},
        vw::content::voxel_edit{.position = {0, 0, 40}, .value = color_ids::gray[2]},
    };

    const auto result = vw::content::edited(*source, edits, registry);

    CHECK(solid_count(*result) == 4);
}

TEST_CASE(
    "growing at the low side shifts the voxels and the pivot with them", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto result = vw::content::resized(*source, vec3i{2, 0, 1}, vec3i{0, 3, 0}, registry);

    REQUIRE(result != nullptr);
    CHECK(result->size() == vec3i{8, 8, 5});
    CHECK(result->pivot() == vec3f{5.f, 2.5f, 3.f});
    CHECK(result->get_color(3, 1, 2) == color_ids::gray[8]);
    CHECK(result->get_color(4, 1, 2) == color_ids::gray[14]);
    CHECK(result->get_color(4, 2, 2) == color_ids::gray[4]);
    CHECK(result->get_color(7, 4, 4) == color_ids::gray[18]);
    CHECK(solid_count(*result) == 4);
}

TEST_CASE(
    "growing at the high side leaves every voxel where it was", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto result = vw::content::resized(*source, vec3i{0, 0, 0}, vec3i{4, 4, 4}, registry);

    REQUIRE(result != nullptr);
    CHECK(result->size() == vec3i{10, 9, 8});
    CHECK(result->pivot() == source->pivot());
    CHECK(result->get_color(1, 1, 1) == color_ids::gray[8]);
    CHECK(result->get_color(5, 4, 3) == color_ids::gray[18]);
    CHECK(solid_count(*result) == 4);
}

TEST_CASE(
    "shrinking cuts off the voxels that no longer fit", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto result =
        vw::content::resized(*source, vec3i{-1, -1, -1}, vec3i{-2, -1, -1}, registry);

    REQUIRE(result != nullptr);
    CHECK(result->size() == vec3i{3, 3, 2});
    CHECK(result->pivot() == vec3f{2.f, 1.5f, 1.f});
    CHECK(result->get_color(0, 0, 0) == color_ids::gray[8]);
    CHECK(result->get_color(1, 0, 0) == color_ids::gray[14]);
    CHECK(result->get_color(1, 1, 0) == color_ids::gray[4]);
    CHECK(solid_count(*result) == 3);
}

TEST_CASE(
    "a volume cannot be resized to nothing", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    CHECK(vw::content::resized(*source, vec3i{-6, 0, 0}, vec3i{0, 0, 0}, registry) == nullptr);
    CHECK(vw::content::resized(*source, vec3i{0, -2, 0}, vec3i{0, -3, 0}, registry) == nullptr);
    CHECK(vw::content::resized(*source, vec3i{0, 0, -5}, vec3i{0, 0, 0}, registry) == nullptr);
}

TEST_CASE(
    "resizing by nothing gives an equal volume", "[rewrite]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto result = vw::content::resized(*source, vec3i{0, 0, 0}, vec3i{0, 0, 0}, registry);

    REQUIRE(result != nullptr);
    CHECK(result->size() == block_size);
    CHECK(result->pivot() == source->pivot());
    CHECK(solid_count(*result) == 4);
}
