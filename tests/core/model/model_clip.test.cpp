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
    "a region outside the volume clamps to nothing", "[clip]"
) {
    const auto outside = vw::content::voxel_bounds{.min = {6, 0, 0}, .max = {8, 2, 2}};
    const auto across  = vw::content::voxel_bounds{.min = {-2, 3, 1}, .max = {1, 9, 1}};

    REQUIRE(!vw::content::clamped(outside, block_size).has_value());

    const auto inside = vw::content::clamped(across, block_size);
    REQUIRE(inside.has_value());
    REQUIRE(inside->min == vec3i{0, 3, 1});
    REQUIRE(inside->max == vec3i{1, 4, 1});
}

TEST_CASE(
    "a copy holds the voxels of its region and the air between them", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto clip = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {2, 2, 1}});

    REQUIRE(clip.size == vec3i{2, 2, 1});
    REQUIRE(clip.at({0, 0, 0}) == color_ids::gray[8]);
    REQUIRE(clip.at({1, 0, 0}) == color_ids::gray[14]);
    REQUIRE(clip.at({1, 1, 0}) == color_ids::gray[4]);
    REQUIRE(clip.at({0, 1, 0}).is_empty());
}

TEST_CASE(
    "a copy remembers its corner relative to the pivot", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto clip = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {2, 2, 1}});

    REQUIRE(clip.corner_from_pivot == vec3f{-2.f, -1.5f, -1.f});
}

TEST_CASE(
    "a copy of a region outside the volume is empty", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto clip = vw::content::copied(*source, {.min = {9, 9, 9}, .max = {10, 10, 10}});

    REQUIRE(clip.empty());
    REQUIRE(!vw::content::occupied_bounds(clip).has_value());
}

TEST_CASE(
    "erasing clears the region and keeps the rest", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto cleared =
        vw::content::erased(*source, {.min = {1, 1, 1}, .max = {2, 1, 1}}, registry);

    REQUIRE(cleared->size() == block_size);
    REQUIRE(cleared->pivot() == source->pivot());
    REQUIRE(cleared->is_empty(1, 1, 1));
    REQUIRE(cleared->is_empty(2, 1, 1));
    REQUIRE(cleared->get_color(2, 2, 1) == color_ids::gray[4]);
    REQUIRE(cleared->get_color(5, 4, 3) == color_ids::gray[18]);
    REQUIRE(solid_count(*source) == 4);
}

TEST_CASE(
    "filling every cell turns the region into a solid block", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto block = vw::content::filled(
        *source,
        {.min = {1, 1, 1}, .max = {2, 2, 2}},
        color_ids::gray[2],
        vw::content::fill_scope::every_cell,
        registry
    );

    REQUIRE(block->size() == block_size);
    REQUIRE(block->pivot() == source->pivot());
    REQUIRE(block->get_color(1, 1, 1) == color_ids::gray[2]);
    REQUIRE(block->get_color(1, 2, 2) == color_ids::gray[2]);
    REQUIRE(block->get_color(2, 2, 1) == color_ids::gray[2]);
    REQUIRE(block->get_color(5, 4, 3) == color_ids::gray[18]);
    REQUIRE(solid_count(*block) == 9);
    REQUIRE(solid_count(*source) == 4);
}

TEST_CASE(
    "filling only the solid cells recolours the shape and keeps its air", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto painted = vw::content::filled(
        *source,
        {.min = {1, 1, 1}, .max = {2, 2, 2}},
        color_ids::gray[2],
        vw::content::fill_scope::solid_only,
        registry
    );

    REQUIRE(painted->get_color(1, 1, 1) == color_ids::gray[2]);
    REQUIRE(painted->get_color(2, 1, 1) == color_ids::gray[2]);
    REQUIRE(painted->get_color(2, 2, 1) == color_ids::gray[2]);
    REQUIRE(painted->is_empty(1, 2, 1));
    REQUIRE(painted->get_color(5, 4, 3) == color_ids::gray[18]);
    REQUIRE(solid_count(*painted) == 4);
}

TEST_CASE(
    "a fill reaching past the volume stops at its edge", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto block = vw::content::filled(
        *source,
        {.min = {4, 3, 2}, .max = {9, 9, 9}},
        color_ids::gray[2],
        vw::content::fill_scope::every_cell,
        registry
    );

    REQUIRE(block->size() == block_size);
    REQUIRE(block->get_color(5, 4, 3) == color_ids::gray[2]);
    REQUIRE(block->get_color(4, 3, 2) == color_ids::gray[2]);
    REQUIRE(solid_count(*block) == 3 + 8);
}

TEST_CASE(
    "a paste lands where the pivot of the target puts it", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto clip   = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {2, 2, 1}});

    auto target = registry.create_unnamed(vec3i{8, 8, 8});
    target->set_pivot(vec3f{4.f, 3.5f, 5.f});

    REQUIRE(vw::content::paste_origin(*target, clip) == vec3i{2, 2, 4});
    REQUIRE(vw::content::paste_origin(*source, clip) == vec3i{1, 1, 1});
}

TEST_CASE(
    "a paste inside the volume keeps its size and pivot", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto clip   = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {2, 2, 1}});

    const auto result =
        vw::content::pasted(*source, clip, {3, 2, 2}, vw::content::paste_mode::keep_air, registry);

    REQUIRE(result->size() == block_size);
    REQUIRE(result->pivot() == source->pivot());
    REQUIRE(result->get_color(3, 2, 2) == color_ids::gray[8]);
    REQUIRE(result->get_color(4, 2, 2) == color_ids::gray[14]);
    REQUIRE(result->get_color(4, 3, 2) == color_ids::gray[4]);
    REQUIRE(result->get_color(1, 1, 1) == color_ids::gray[8]);
    REQUIRE(solid_count(*result) == 7);
}

TEST_CASE(
    "the air of a clip spares the target unless the paste replaces", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto clip   = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {2, 2, 1}});

    auto target = registry.create_unnamed(block_size);
    {
        vw::content::model_writer writer{*target};
        writer.set(1, 2, 1, color_ids::gray[10]);
        writer.set(1, 1, 1, color_ids::gray[10]);
    }

    const auto kept =
        vw::content::pasted(*target, clip, {1, 1, 1}, vw::content::paste_mode::keep_air, registry);
    const auto replaced =
        vw::content::pasted(*target, clip, {1, 1, 1}, vw::content::paste_mode::replace, registry);

    REQUIRE(kept->get_color(1, 1, 1) == color_ids::gray[8]);
    REQUIRE(kept->get_color(1, 2, 1) == color_ids::gray[10]);
    REQUIRE(replaced->get_color(1, 1, 1) == color_ids::gray[8]);
    REQUIRE(replaced->is_empty(1, 2, 1));
}

TEST_CASE(
    "a paste past the edge grows the volume and moves the pivot", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto clip   = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {2, 2, 1}});

    const auto result =
        vw::content::pasted(*source, clip, {-2, 4, 3}, vw::content::paste_mode::keep_air, registry);

    REQUIRE(result->size() == vec3i{8, 6, 4});
    REQUIRE(result->pivot() == vec3f{5.f, 2.5f, 2.f});
    REQUIRE(result->get_color(0, 4, 3) == color_ids::gray[8]);
    REQUIRE(result->get_color(1, 4, 3) == color_ids::gray[14]);
    REQUIRE(result->get_color(1, 5, 3) == color_ids::gray[4]);
    REQUIRE(result->get_color(3, 1, 1) == color_ids::gray[8]);
    REQUIRE(result->get_color(7, 4, 3) == color_ids::gray[18]);
    REQUIRE(solid_count(*result) == 7);
}

TEST_CASE(
    "the air rim of a clip does not grow the volume", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto clip   = vw::content::copied(*source, {.min = {0, 0, 0}, .max = {2, 2, 2}});

    const auto result = vw::content::pasted(
        *source, clip, {-1, -1, -1}, vw::content::paste_mode::replace, registry
    );

    REQUIRE(result->size() == block_size);
    REQUIRE(result->get_color(0, 0, 0) == color_ids::gray[8]);
    REQUIRE(result->get_color(1, 0, 0) == color_ids::gray[14]);
    REQUIRE(result->get_color(1, 1, 0) == color_ids::gray[4]);
    REQUIRE(result->is_empty(1, 1, 1));
}

TEST_CASE(
    "an empty clip pastes as a plain copy", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);

    const auto result = vw::content::pasted(
        *source, vw::content::voxel_clip{}, {0, 0, 0}, vw::content::paste_mode::replace, registry
    );

    REQUIRE(result->size() == block_size);
    REQUIRE(solid_count(*result) == 4);
}

TEST_CASE(
    "a mirrored clip keeps its box and swaps its sides", "[clip]"
) {
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto clip   = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {2, 2, 1}});

    const auto mirror = vw::content::reoriented(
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
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto clip   = vw::content::copied(*source, {.min = {1, 1, 1}, .max = {4, 2, 1}});

    const auto turned = vw::content::reoriented(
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
    vw::content::model_registry registry;
    const auto source = make_block(registry);
    const auto region = vw::content::voxel_bounds{.min = {0, 0, 0}, .max = {5, 4, 3}};
    const auto clip   = vw::content::copied(*source, region);

    const auto result = vw::content::pasted(
        *source,
        clip,
        vw::content::paste_origin(*source, clip),
        vw::content::paste_mode::replace,
        registry
    );

    REQUIRE(result->size() == block_size);
    REQUIRE(result->pivot() == source->pivot());
    REQUIRE(solid_count(*result) == 4);
    REQUIRE(result->get_color(5, 4, 3) == color_ids::gray[18]);
}
