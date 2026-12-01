#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.sculptor.clipboard;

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
    "a region outside the volume clamps to nothing", "[clip]"
) {
    const auto outside = vw::content::voxel_bounds{.min = {6, 0, 0}, .max = {8, 2, 2}};
    const auto across  = vw::content::voxel_bounds{.min = {-2, 3, 1}, .max = {1, 9, 1}};

    REQUIRE(!vw::sculptor::clamped(outside, block_size).has_value());

    const auto inside = vw::sculptor::clamped(across, block_size);
    REQUIRE(inside.has_value());
    REQUIRE(inside->min == vec3i{0, 3, 1});
    REQUIRE(inside->max == vec3i{1, 4, 1});
}

TEST_CASE(
    "a copy holds the voxels of its region and the air between them", "[clip]"
) {
    const auto source = make_block();

    const auto clip = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {2, 2, 1}});

    REQUIRE(clip.size == vec3i{2, 2, 1});
    REQUIRE(clip.at({0, 0, 0}) == color_ids::gray[8]);
    REQUIRE(clip.at({1, 0, 0}) == color_ids::gray[14]);
    REQUIRE(clip.at({1, 1, 0}) == color_ids::gray[4]);
    REQUIRE(clip.at({0, 1, 0}).is_empty());
}

TEST_CASE(
    "a copy remembers its corner relative to the pivot", "[clip]"
) {
    const auto source = make_block();

    const auto clip = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {2, 2, 1}});

    REQUIRE(clip.corner_from_pivot == vec3f{-2.f, -1.5f, -1.f});
}

TEST_CASE(
    "a copy of a region outside the volume is empty", "[clip]"
) {
    const auto source = make_block();

    const auto clip = vw::sculptor::copied(source.read(), {.min = {9, 9, 9}, .max = {10, 10, 10}});

    REQUIRE(clip.empty());
    REQUIRE(!vw::sculptor::occupied_bounds(clip).has_value());
}

TEST_CASE(
    "erasing clears the region and keeps the rest", "[clip]"
) {
    const auto source = make_block();

    const auto cleared = vw::sculptor::erased(source.read(), {.min = {1, 1, 1}, .max = {2, 1, 1}});

    REQUIRE(cleared->read().size() == block_size);
    REQUIRE(cleared->read().pivot() == source.read().pivot());
    REQUIRE(cleared->read().voxel_at({1, 1, 1}).is_empty());
    REQUIRE(cleared->read().voxel_at({2, 1, 1}).is_empty());
    REQUIRE(cleared->read().voxel_at({2, 2, 1}).color == color_ids::gray[4]);
    REQUIRE(cleared->read().voxel_at({5, 4, 3}).color == color_ids::gray[18]);
    REQUIRE(solid_count(source.read()) == 4);
}

TEST_CASE(
    "filling every cell turns the region into a solid block", "[clip]"
) {
    const auto source = make_block();

    const auto block = vw::sculptor::filled(
        source.read(),
        {.min = {1, 1, 1}, .max = {2, 2, 2}},
        color_ids::gray[2],
        vw::sculptor::fill_scope::every_cell
    );

    REQUIRE(block->read().size() == block_size);
    REQUIRE(block->read().pivot() == source.read().pivot());
    REQUIRE(block->read().voxel_at({1, 1, 1}).color == color_ids::gray[2]);
    REQUIRE(block->read().voxel_at({1, 2, 2}).color == color_ids::gray[2]);
    REQUIRE(block->read().voxel_at({2, 2, 1}).color == color_ids::gray[2]);
    REQUIRE(block->read().voxel_at({5, 4, 3}).color == color_ids::gray[18]);
    REQUIRE(solid_count(block->read()) == 9);
    REQUIRE(solid_count(source.read()) == 4);
}

TEST_CASE(
    "filling only the solid cells recolours the shape and keeps its air", "[clip]"
) {
    const auto source = make_block();

    const auto painted = vw::sculptor::filled(
        source.read(),
        {.min = {1, 1, 1}, .max = {2, 2, 2}},
        color_ids::gray[2],
        vw::sculptor::fill_scope::solid_only
    );

    REQUIRE(painted->read().voxel_at({1, 1, 1}).color == color_ids::gray[2]);
    REQUIRE(painted->read().voxel_at({2, 1, 1}).color == color_ids::gray[2]);
    REQUIRE(painted->read().voxel_at({2, 2, 1}).color == color_ids::gray[2]);
    REQUIRE(painted->read().voxel_at({1, 2, 1}).is_empty());
    REQUIRE(painted->read().voxel_at({5, 4, 3}).color == color_ids::gray[18]);
    REQUIRE(solid_count(painted->read()) == 4);
}

TEST_CASE(
    "a fill reaching past the volume stops at its edge", "[clip]"
) {
    const auto source = make_block();

    const auto block = vw::sculptor::filled(
        source.read(),
        {.min = {4, 3, 2}, .max = {9, 9, 9}},
        color_ids::gray[2],
        vw::sculptor::fill_scope::every_cell
    );

    REQUIRE(block->read().size() == block_size);
    REQUIRE(block->read().voxel_at({5, 4, 3}).color == color_ids::gray[2]);
    REQUIRE(block->read().voxel_at({4, 3, 2}).color == color_ids::gray[2]);
    REQUIRE(solid_count(block->read()) == 3 + 8);
}

TEST_CASE(
    "a paste lands where the pivot of the target puts it", "[clip]"
) {
    const auto source = make_block();
    const auto clip   = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {2, 2, 1}});

    auto target = vw::content::model_draft::create(vec3i{8, 8, 8});
    target->set_pivot(vec3f{4.f, 3.5f, 5.f}).value();

    REQUIRE(vw::sculptor::paste_origin(target->read(), clip) == vec3i{2, 2, 4});
    REQUIRE(vw::sculptor::paste_origin(source.read(), clip) == vec3i{1, 1, 1});
}

TEST_CASE(
    "a paste inside the volume keeps its size and pivot", "[clip]"
) {
    const auto source = make_block();
    const auto clip   = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {2, 2, 1}});

    const auto result =
        vw::sculptor::pasted(source.read(), clip, {3, 2, 2}, vw::sculptor::paste_mode::keep_air);

    REQUIRE(result->read().size() == block_size);
    REQUIRE(result->read().pivot() == source.read().pivot());
    REQUIRE(result->read().voxel_at({3, 2, 2}).color == color_ids::gray[8]);
    REQUIRE(result->read().voxel_at({4, 2, 2}).color == color_ids::gray[14]);
    REQUIRE(result->read().voxel_at({4, 3, 2}).color == color_ids::gray[4]);
    REQUIRE(result->read().voxel_at({1, 1, 1}).color == color_ids::gray[8]);
    REQUIRE(solid_count(result->read()) == 7);
}

TEST_CASE(
    "the air of a clip spares the target unless the paste replaces", "[clip]"
) {
    const auto source = make_block();
    const auto clip   = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {2, 2, 1}});

    auto target = vw::content::model_draft::create(block_size);
    target->set_voxel({1, 2, 1}, color_ids::gray[10]).value();
    target->set_voxel({1, 1, 1}, color_ids::gray[10]).value();

    const auto kept =
        vw::sculptor::pasted(target->read(), clip, {1, 1, 1}, vw::sculptor::paste_mode::keep_air);
    const auto replaced =
        vw::sculptor::pasted(target->read(), clip, {1, 1, 1}, vw::sculptor::paste_mode::replace);

    REQUIRE(kept->read().voxel_at({1, 1, 1}).color == color_ids::gray[8]);
    REQUIRE(kept->read().voxel_at({1, 2, 1}).color == color_ids::gray[10]);
    REQUIRE(replaced->read().voxel_at({1, 1, 1}).color == color_ids::gray[8]);
    REQUIRE(replaced->read().voxel_at({1, 2, 1}).is_empty());
}

TEST_CASE(
    "a paste past the edge grows the volume and moves the pivot", "[clip]"
) {
    const auto source = make_block();
    const auto clip   = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {2, 2, 1}});

    const auto result =
        vw::sculptor::pasted(source.read(), clip, {-2, 4, 3}, vw::sculptor::paste_mode::keep_air);

    REQUIRE(result->read().size() == vec3i{8, 6, 4});
    REQUIRE(result->read().pivot() == vec3f{5.f, 2.5f, 2.f});
    REQUIRE(result->read().voxel_at({0, 4, 3}).color == color_ids::gray[8]);
    REQUIRE(result->read().voxel_at({1, 4, 3}).color == color_ids::gray[14]);
    REQUIRE(result->read().voxel_at({1, 5, 3}).color == color_ids::gray[4]);
    REQUIRE(result->read().voxel_at({3, 1, 1}).color == color_ids::gray[8]);
    REQUIRE(result->read().voxel_at({7, 4, 3}).color == color_ids::gray[18]);
    REQUIRE(solid_count(result->read()) == 7);
}

TEST_CASE(
    "the air rim of a clip does not grow the volume", "[clip]"
) {
    const auto source = make_block();
    const auto clip   = vw::sculptor::copied(source.read(), {.min = {0, 0, 0}, .max = {2, 2, 2}});

    const auto result =
        vw::sculptor::pasted(source.read(), clip, {-1, -1, -1}, vw::sculptor::paste_mode::replace);

    REQUIRE(result->read().size() == block_size);
    REQUIRE(result->read().voxel_at({0, 0, 0}).color == color_ids::gray[8]);
    REQUIRE(result->read().voxel_at({1, 0, 0}).color == color_ids::gray[14]);
    REQUIRE(result->read().voxel_at({1, 1, 0}).color == color_ids::gray[4]);
    REQUIRE(result->read().voxel_at({1, 1, 1}).is_empty());
}

TEST_CASE(
    "an empty clip pastes as a plain copy", "[clip]"
) {
    const auto source = make_block();

    const auto result = vw::sculptor::pasted(
        source.read(), vw::sculptor::voxel_clip{}, {0, 0, 0}, vw::sculptor::paste_mode::replace
    );

    REQUIRE(result->read().size() == block_size);
    REQUIRE(solid_count(result->read()) == 4);
}

TEST_CASE(
    "a mirrored clip keeps its box and swaps its sides", "[clip]"
) {
    const auto source = make_block();
    const auto clip   = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {2, 2, 1}});

    const auto mirror = vw::sculptor::reoriented(
        clip, vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );

    REQUIRE(mirror.size == clip.size);
    REQUIRE(mirror.corner_from_pivot == clip.corner_from_pivot);
    REQUIRE(mirror.at({1, 0, 0}) == color_ids::gray[8]);
    REQUIRE(mirror.at({0, 0, 0}) == color_ids::gray[14]);
    REQUIRE(mirror.at({0, 1, 0}) == color_ids::gray[4]);
    REQUIRE(mirror.at({1, 1, 0}).is_empty());
}

TEST_CASE(
    "a turned clip swaps its sizes and stays around its centre", "[clip]"
) {
    const auto source = make_block();
    const auto clip   = vw::sculptor::copied(source.read(), {.min = {1, 1, 1}, .max = {4, 2, 1}});

    const auto turned = vw::sculptor::reoriented(
        clip, vw::content::rotated_orientation(vw::content::voxel_axis::z, 1)
    );

    REQUIRE(clip.size == vec3i{4, 2, 1});
    REQUIRE(turned.size == vec3i{2, 4, 1});
    REQUIRE(turned.corner_from_pivot == clip.corner_from_pivot + vec3f{1.f, -1.f, 0.f});
    REQUIRE(turned.at({1, 0, 0}) == color_ids::gray[8]);
    REQUIRE(turned.at({1, 1, 0}) == color_ids::gray[14]);
    REQUIRE(turned.at({0, 1, 0}) == color_ids::gray[4]);
}

TEST_CASE(
    "a clip pasted back where it was copied changes nothing", "[clip]"
) {
    const auto source = make_block();
    const auto region = vw::content::voxel_bounds{.min = {0, 0, 0}, .max = {5, 4, 3}};
    const auto clip   = vw::sculptor::copied(source.read(), region);

    const auto result = vw::sculptor::pasted(
        source.read(),
        clip,
        vw::sculptor::paste_origin(source.read(), clip),
        vw::sculptor::paste_mode::replace
    );

    REQUIRE(result->read().size() == block_size);
    REQUIRE(result->read().pivot() == source.read().pivot());
    REQUIRE(solid_count(result->read()) == 4);
    REQUIRE(result->read().voxel_at({5, 4, 3}).color == color_ids::gray[18]);
}
