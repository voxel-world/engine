#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

using namespace vw;

namespace {

constexpr voxel lamp{color_ids::red[5], material_ids::lamp};
constexpr voxel rock{color_ids::gray[5], material_ids::stone};
constexpr vec3i source{3, 5, 2};

struct emitter_scene {
    ecs::world world;
    gfx::surface_emitters lights;
    material_levels emission = world.catalog().materials.emission();

    emitter_scene() {
        world.system<ecs::world_grid_system>().set_grid(
            std::make_unique<ecs::world_grid>(world, 1)
        );
        place_source(lamp);
        update();
        REQUIRE(lights.get_records().size() == 1);
        REQUIRE(lights.get_scanned_chunks() == 1);
    }

    auto grid() -> ecs::world_grid& {
        return *world.system<ecs::world_grid_system>().grid();
    }

    auto place_source(
        voxel value
    ) -> void {
        grid().register_column({0, 0}, {});
        auto edit = grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(source, value));
        REQUIRE(edit->commit());
        REQUIRE(grid().get_voxel(source) == value);
    }

    auto update(
        vec3f eye = {}
    ) -> void {
        lights.update(world, {.emission = emission, .carried = {}, .eye = eye});
    }
};

}  // namespace

TEST_CASE(
    "surface emitters skip non-emitting edit batches but keep shadow seals current",
    "[surface_light][world_edit]"
) {
    emitter_scene scene;
    auto& grid = scene.grid();
    REQUIRE(grid.fill_voxels({10, 10, 10}, {19, 19, 19}, rock) == 1000);
    grid.set_voxel({8, 8, 8}, rock);
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 0);
    gfx::surface_emitters fresh;
    fresh.update(scene.world, {.emission = scene.emission, .carried = {}, .eye = {}});
    CHECK(std::ranges::equal(scene.lights.get_records(), fresh.get_records()));

    grid.set_voxel({8, 8, 8}, {});
    grid.set_voxel(source, rock);
    grid.set_voxel({9, 8, 8}, rock);
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 1);
    CHECK(scene.lights.get_records().empty());
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 0);
}

TEST_CASE(
    "surface emitters detect an untracked revision and recover after the edit cursor expires",
    "[surface_light][world_edit]"
) {
    emitter_scene scene;
    auto& grid = scene.grid();
    auto* held = grid.get_chunk({});
    REQUIRE(held != nullptr);
    held->set_voxel(source, rock);
    grid.set_voxel({9, 8, 8}, rock);
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 1);
    CHECK(scene.lights.get_records().empty());

    const auto cursor = grid.edit_serial();
    grid.set_voxel(source, lamp);
    for (int32 i = 0; i < 1024 && grid.edits_since(cursor); ++i) {
        grid.set_voxel({9, 8, 8}, i % 2 == 0 ? voxel{} : rock);
    }
    REQUIRE_FALSE(grid.edits_since(cursor));
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 1);
    CHECK(scene.lights.get_records().size() == 1);
    grid.set_voxel({7, 7, 7}, rock);
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 0);
}

TEST_CASE(
    "surface emitters refresh replaced chunks, window entries and custom material levels",
    "[surface_light][world_edit]"
) {
    emitter_scene scene;
    auto& grid = scene.grid();
    grid.unload_column({0, 0});
    scene.place_source(rock);
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 1);
    CHECK(scene.lights.get_records().empty());

    scene.emission[material_ids::stone.value] = 9;
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 1);
    REQUIRE(scene.lights.get_records().size() == 1);
    CHECK(scene.lights.get_records().front().range == 9.0F);
    grid.set_voxel(source, {});
    scene.update();
    CHECK(scene.lights.get_records().empty());
    scene.update({1024.0F, 0.0F, 0.0F});
    grid.set_voxel(source, lamp);
    scene.update();
    CHECK(scene.lights.get_scanned_chunks() == 1);
    CHECK(scene.lights.get_records().size() == 1);
}

TEST_CASE(
    "a slab of glowing voxels becomes one box and keeps its place", "[surface_light]"
) {
    std::vector<content::emitting_voxel> voxels;
    for (uint8 z = 0; z < 4; ++z) {
        for (uint8 x = 0; x < 8; ++x) {
            voxels.push_back({.x = x, .y = 3, .z = z, .level = 12});
        }
    }
    std::vector<gfx::gpu_surface_emitter> made;
    gfx::merge_emitting_voxels(voxels, {64, 0, -64}, made);
    REQUIRE(made.size() == 1);
    CHECK(made[0].position == vec3f{68.0F, 3.5F, -62.0F});
    CHECK(made[0].half_size == vec3f{4.0F, 0.5F, 2.0F});
    CHECK(made[0].range == 12.0F);
}

TEST_CASE(
    "voxels that part or glow differently stay apart", "[surface_light]"
) {
    const std::vector<content::emitting_voxel> voxels{
        {.x = 0, .y = 0, .z = 0, .level = 9},
        {.x = 2, .y = 0, .z = 0, .level = 9},
        {.x = 3, .y = 0, .z = 0, .level = 5},
    };
    std::vector<gfx::gpu_surface_emitter> made;
    gfx::merge_emitting_voxels(voxels, {}, made);
    CHECK(made.size() == 3);
    CHECK(gfx::surface_emitter_power({1, 1, 1}) == 1.0F);
}

TEST_CASE(
    "a glowing box never covers a voxel that does not glow", "[surface_light]"
) {
    const std::vector<content::emitting_voxel> voxels{
        {.x = 0, .y = 0, .z = 0, .level = 9},
        {.x = 1, .y = 0, .z = 0, .level = 9},
        {.x = 0, .y = 0, .z = 1, .level = 9},
    };
    std::vector<gfx::gpu_surface_emitter> made;
    gfx::merge_emitting_voxels(voxels, {}, made);
    float32 volume = 0.0F;
    for (const auto& each : made) {
        volume += 8.0F * each.half_size.x * each.half_size.y * each.half_size.z;
    }
    CHECK(made.size() == 2);
    CHECK(volume == 3.0F);
}

TEST_CASE(
    "an emitter seal follows its place and the world around it", "[surface_light]"
) {
    const gfx::gpu_surface_emitter still{.position = {4.5F, 9.5F, -3.5F}, .half_size = vec3f{0.5F}};
    gfx::gpu_surface_emitter moved = still;
    moved.position.x += 0.01F;
    gfx::gpu_surface_emitter dimmed = still;
    dimmed.power                    = 0.25F;

    const uint32 seal = gfx::surface_emitter_seal(still, 7);
    CHECK(seal != 0);
    CHECK(seal <= 0xFFFFU);
    CHECK(gfx::surface_emitter_seal(dimmed, 7) == seal);
    CHECK(gfx::surface_emitter_seal(moved, 7) != seal);
    CHECK(gfx::surface_emitter_seal(still, 8) != seal);
}

TEST_CASE(
    "touching emitters become one body", "[surface_light]"
) {
    const auto box = [](vec3f low, vec3f high) -> gfx::gpu_surface_emitter {
        return {.position = (low + high) * 0.5F, .half_size = (high - low) * 0.5F};
    };
    std::array boxes{
        box({-8.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 8.0F}),
        box({0.0F, 0.0F, 0.0F}, {3.0F, 1.0F, 2.0F}),
        box({3.0F, 0.0F, 2.0F}, {4.0F, 1.0F, 3.0F}),
        box({20.0F, 0.0F, 0.0F}, {21.0F, 1.0F, 1.0F}),
    };
    std::array<gfx::gpu_surface_emitter*, 4> all{&boxes[0], &boxes[1], &boxes[2], &boxes[3]};
    CHECK(gfx::join_touching_emitters(all) == 3);

    const auto number = [&](std::size_t at) -> uint32 { return boxes[at].body & 0xFFFFU; };
    CHECK(number(0) != 0);
    CHECK(number(0) == number(1));
    CHECK(number(1) != number(2));
    CHECK(number(2) != number(3));
    CHECK((boxes[0].body >> 16U) == 17);
    CHECK((boxes[3].body >> 16U) == 0);
}

TEST_CASE(
    "only lights that differ from the last frame widen the changed box", "[surface_light]"
) {
    const auto at = [](float32 x) -> gfx::gpu_surface_emitter {
        return {.position = {x, 0.0F, 0.0F}, .range = 4.0F, .half_size = vec3f{0.5F}};
    };
    const std::vector still{at(0.0F), at(50.0F)};
    CHECK(gfx::surface_emitter_changes({}, {}).empty());
    CHECK(gfx::surface_emitter_changes(still, still).empty());

    const std::vector moved{at(0.0F), at(60.0F)};
    const auto around = gfx::surface_emitter_changes(still, moved);
    CHECK_FALSE(around.empty());
    CHECK(around.low == vec3f{44.5F, -5.5F, -5.5F});
    CHECK(around.high == vec3f{65.5F, 5.5F, 5.5F});

    const std::vector fewer{at(50.0F)};
    const auto shifted = gfx::surface_emitter_changes(still, fewer);
    CHECK(shifted.low.x == -5.5F);
    CHECK(shifted.high.x == 55.5F);

    auto dimmed     = still;
    dimmed[0].power = 0.5F;
    CHECK(gfx::surface_emitter_changes(still, dimmed).high.x == 5.5F);
}

TEST_CASE(
    "every voxel a light reaches lies in a lit tile and far ones stay dark", "[surface_light]"
) {
    const std::vector<gfx::gpu_surface_emitter> lights{
        {.position = {-13.5F, 9.0F, 40.5F}, .range = 16.0F, .half_size = vec3f{0.5F}},
        {.position = {100.0F, -20.0F, -60.0F}, .range = 5.0F, .half_size = {4.0F, 0.5F, 2.0F}},
    };
    gfx::surface_lit_tiles tiles;
    tiles.build(lights, {3.0F, 5.0F, -7.0F}, false);

    bool covered = true;
    for (const auto& each : lights) {
        const vec3f reach = each.half_size + vec3f{each.range};
        for (float32 z = -reach.z; z <= reach.z; z += 1.0F) {
            for (float32 y = -reach.y; y <= reach.y; y += 1.0F) {
                for (float32 x = -reach.x; x <= reach.x; x += 1.0F) {
                    const vec3f outside{
                        std::max(std::abs(x) - each.half_size.x, 0.0F),
                        std::max(std::abs(y) - each.half_size.y, 0.0F),
                        std::max(std::abs(z) - each.half_size.z, 0.0F),
                    };
                    if (math::dot(outside, outside) < each.range * each.range) {
                        covered &= tiles.lit(each.position + vec3f{x, y, z});
                    }
                }
            }
        }
    }
    CHECK(covered);
    CHECK_FALSE(tiles.lit({40.0F, 9.0F, 40.0F}));
    CHECK_FALSE(tiles.lit({100.0F, 20.0F, -60.0F}));
    CHECK(tiles.lit({5000.0F, 0.0F, 0.0F}));

    tiles.build(lights, {3.0F, 5.0F, -7.0F}, true);
    CHECK(tiles.lit({40.0F, 9.0F, 40.0F}));
}

TEST_CASE(
    "near lights hold every light that reaches a voxel, in the order of the list",
    "[gfx][surface_light]"
) {
    std::vector<gfx::gpu_surface_emitter> lights;
    for (int32 i = 0; i < 60; ++i) {
        lights.push_back({
            .position =
                {static_cast<float32>((i * 37) % 120) - 60.0F,
                 static_cast<float32>((i * 11) % 30) - 15.0F,
                 static_cast<float32>((i * 53) % 110) - 55.0F},
            .range     = 4.0F + static_cast<float32>(i % 13),
            .half_size = vec3f{0.5F * static_cast<float32>(1 + (i % 8))},
        });
    }
    gfx::surface_near_lights near;
    near.build(lights, {3.0F, 5.0F, -7.0F});
    CHECK(near.holds({3.0F, 5.0F, -7.0F}));
    CHECK_FALSE(near.holds({40.0F, 5.0F, -7.0F}));

    bool covered        = true;
    bool ordered        = true;
    std::size_t longest = 0;
    for (float32 z = -80.5F; z < 80.0F; z += 5.0F) {
        for (float32 y = -40.5F; y < 40.0F; y += 5.0F) {
            for (float32 x = -80.5F; x < 80.0F; x += 5.0F) {
                const auto found = near.near({x, y, z});
                REQUIRE(found);
                ordered &= std::ranges::is_sorted(*found, std::less_equal{});
                longest = std::max(longest, found->size());
                for (uint32 i = 0; i < lights.size(); ++i) {
                    const vec3f apart = lights[i].position - vec3f{x, y, z};
                    const vec3f outside{
                        std::max(std::abs(apart.x) - lights[i].half_size.x, 0.0F),
                        std::max(std::abs(apart.y) - lights[i].half_size.y, 0.0F),
                        std::max(std::abs(apart.z) - lights[i].half_size.z, 0.0F),
                    };
                    if (math::dot(outside, outside) < lights[i].range * lights[i].range) {
                        covered &= std::ranges::contains(*found, i);
                    }
                }
            }
        }
    }
    CHECK(covered);
    CHECK(ordered);
    CHECK(longest < lights.size());
    CHECK_FALSE(near.near({5000.0F, 0.0F, 0.0F}));

    const std::vector<gfx::gpu_surface_emitter> crowd(
        1024, {.position = {}, .range = 200.0F, .half_size = vec3f{0.5F}}
    );
    near.build(crowd, {});
    CHECK_FALSE(near.near({}));
}
