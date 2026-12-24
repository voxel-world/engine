#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.testing;

using namespace vw;

namespace {

struct stocked_world {
    ecs::world world;
    content::model_library library{
        world.system<ecs::model_system>().store(), world.catalog(), VW_ASSET_DIR
    };
    content::asset_storage assets{testing::shelf().parser(), library};
};

}  // namespace

TEST_CASE(
    "laid ground stands at its surface height across its reach and nowhere beyond", "[testing]"
) {
    ecs::world w;
    const testing::flat_ground ground{.surface_y = 20, .reach = 1};
    const auto& grid = testing::lay_ground(w, ground);

    constexpr int32 side = ecs::chunk::size;
    for (const int32 x : {-side, -1, 0, 5, (2 * side) - 1}) {
        for (const int32 z : {-side, 0, 3, (2 * side) - 1}) {
            CHECK(grid.get_surface_voxel_y(x, z) == 20);
        }
    }
    CHECK_FALSE(grid.get_surface_voxel_y(2 * side, 0).has_value());
    CHECK_FALSE(grid.get_surface_voxel_y(0, (-side) - 1).has_value());
    CHECK(grid.column_count() == 9);
}

TEST_CASE(
    "the default ground surface is where level plains put it", "[testing]"
) {
    const game::overworld_tile_builder plains{testing::level_plains()};
    const testing::flat_ground ground{};
    for (const vec2i at : {vec2i{5, 3}, vec2i{0, 0}, vec2i{-40, 70}}) {
        CHECK(plains.relief().surface_height_at(at.x, at.y) == ground.surface_y);
    }
}

TEST_CASE(
    "laid terrain holds the very columns its generator makes, seams included", "[testing]"
) {
    ecs::world w;
    const auto& grid = testing::lay_terrain(
        w, std::make_unique<game::overworld_tile_builder>(testing::level_plains()), {.reach = 1}
    );

    constexpr int32 side = ecs::chunk::size;
    CHECK(grid.column_count() == 9);
    CHECK_FALSE(grid.get_surface_voxel_y(2 * side, 0).has_value());

    game::overworld_tile_builder plains{testing::level_plains()};
    for (const vec2i column : {vec2i{0, 0}, vec2i{-1, 1}, vec2i{1, -1}}) {
        auto made = ecs::assemble_column(plains, {}, column, ecs::default_world_units_per_voxel);
        while (!made.solid.empty()) {
            static_cast<void>(
                made.chunk_at(made.solid.front().y, ecs::default_world_units_per_voxel)
            );
        }
        std::ranges::sort(made.chunks, std::ranges::greater{}, [](const auto& c) {
            return c.coord.y;
        });
        CHECK(
            std::ranges::equal(
                grid.column_levels(column),
                made.chunks | std::views::reverse | std::views::transform([](const auto& c) {
                    return c.coord.y;
                })
            )
        );
        for (int32 z = 0; z < side; z += 9) {
            for (int32 x = 0; x < side; x += 7) {
                std::optional<int32> top;
                for (const auto& c : made.chunks) {
                    const auto voxels = c.voxels.read();
                    for (int32 y = side - 1; y >= 0 && !top; --y) {
                        if (!voxels.voxel_at({x, y, z}).is_empty()) {
                            top = (c.coord.y * side) + y;
                        }
                    }
                }
                const int32 wx = (column.x * side) + x;
                const int32 wz = (column.y * side) + z;
                INFO("at " << wx << ", " << wz);
                CHECK(grid.get_surface_voxel_y(wx, wz) == top);
            }
        }
    }

    const auto& middle = *grid.find_chunk({0, 0, 0})->get_volume();
    for (const spatial::cube::face face : spatial::cube::faces) {
        CHECK(middle.has_boundary_slice(face));
    }
}

TEST_CASE(
    "laid flat ground knows its seams and the air above", "[testing]"
) {
    ecs::world w;
    const auto& grid   = testing::lay_ground(w, {.reach = 1});
    const auto& middle = *grid.find_chunk({0, 0, 0})->get_volume();
    const auto& corner = *grid.find_chunk({1, 0, 1})->get_volume();
    for (const spatial::cube::face face : spatial::cube::faces) {
        CHECK(middle.has_boundary_slice(face) == (face != spatial::cube::face::neg_y));
    }
    CHECK_FALSE(corner.has_boundary_slice(spatial::cube::face::pos_x));
    CHECK(corner.has_boundary_slice(spatial::cube::face::neg_x));
}

TEST_CASE(
    "a world stands on laid ground within one tick", "[testing]"
) {
    ecs::world w;
    testing::lay_ground(w, {.units_per_voxel = 8});

    const auto& grids = w.system<ecs::world_grid_system>();
    REQUIRE(grids.has_grid());
    CHECK_FALSE(grids.has_generator());
    CHECK(grids.grid()->world_units_per_voxel() == 8);
    CHECK(w.tick_count() == 0);
}

TEST_CASE(
    "laying ground stays within the test world budget", "[testing]"
) {
    const auto started = std::chrono::steady_clock::now();
    {
        ecs::world w;
        testing::lay_ground(w);
    }
    const auto spent =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    INFO("laying ground took " << spent << " ms in " << build_info::build_type);
    if (build_info::build_type == "Release") {
        CHECK(spent < 50.0F);
    }
}

TEST_CASE(
    "laying level plains stays within the test world budget", "[testing]"
) {
    const auto started = std::chrono::steady_clock::now();
    {
        ecs::world w;
        testing::lay_terrain(
            w, std::make_unique<game::overworld_tile_builder>(testing::level_plains())
        );
    }
    const auto spent =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    INFO("laying plains took " << spent << " ms in " << build_info::build_type);
    if (build_info::build_type == "Release") {
        CHECK(spent < 50.0F);
    }
}

TEST_CASE(
    "a prefab taken twice from the shelf is read from disk once", "[testing]"
) {
    const content::asset_ref humanoid{"prefabs/p_humanoid.vox"};

    stocked_world first;
    testing::shelf().load(first.assets, "p_humanoid", humanoid);
    REQUIRE(first.assets.get_prefab("p_humanoid") != nullptr);
    const uint32 reads = testing::shelf().disk_reads();
    REQUIRE(reads > 0);

    stocked_world second;
    testing::shelf().load(second.assets, "p_humanoid", humanoid);
    CHECK(testing::shelf().disk_reads() == reads);
    REQUIRE(second.assets.get_prefab("p_humanoid") != nullptr);
    CHECK(*second.assets.get_prefab("p_humanoid") == *first.assets.get_prefab("p_humanoid"));

    ecs::world plain;
    content::model_library library{
        plain.system<ecs::model_system>().store(), plain.catalog(), VW_ASSET_DIR
    };
    for (const auto& ent : second.assets.get_prefab("p_humanoid")->entities) {
        const auto source = ent.value_of("model");
        if (source.empty()) {
            continue;
        }
        const content::asset_ref model{source};
        const auto shelved = second.library.find(model);
        const auto read    = library.load(model);
        REQUIRE(read.has_value());
        const auto shelved_view = shelved.read();
        const auto read_view    = read->read();
        REQUIRE(shelved_view.has_value());
        REQUIRE(read_view.has_value());
        CHECK(shelved_view->size() == read_view->size());
        const auto shelved_bounds = content::occupied_bounds(*shelved_view);
        const auto read_bounds    = content::occupied_bounds(*read_view);
        REQUIRE(shelved_bounds.has_value() == read_bounds.has_value());
        if (read_bounds) {
            CHECK(shelved_bounds->min == read_bounds->min);
            CHECK(shelved_bounds->max == read_bounds->max);
        }
    }
}

TEST_CASE(
    "waiting stops as soon as the condition holds and gives up at its limit", "[testing]"
) {
    int32 steps = 0;
    CHECK(testing::wait_until([&] { return steps == 3; }, [&] { ++steps; }));
    CHECK(steps == 3);

    steps = 0;
    CHECK_FALSE(testing::wait_until([] { return false; }, [&] { ++steps; }, 5));
    CHECK(steps == 5);
}
