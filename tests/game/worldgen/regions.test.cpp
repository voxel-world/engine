#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;
using ::vw::content::region_cell_voxels;
using ::vw::content::region_raster_side;
using ::vw::content::tile_side_voxels;
using ::vw::content::void_region;
using ::vw::content::world_tile_max;
using ::vw::content::world_tile_min;

namespace {

auto map_params() -> region_map::params {
    const terrain_params p{};
    return region_map::params{
        .seed           = p.seed,
        .spacing_voxels = p.region_spacing_voxels,
        .jitter         = p.region_jitter,
        .warp_voxels    = p.region_warp_voxels,
        .warp_frequency = p.region_warp_frequency,
    };
}

}  // namespace

TEST_CASE(
    "a region id names its cell and keeps the kind of the world rule", "[world][regions]"
) {
    for (const vec2i cell : {vec2i{0, 0}, vec2i{-5, 7}, vec2i{40, -40}}) {
        const auto id = region_registry::id_of(cell);
        REQUIRE(id != void_region);
        REQUIRE(region_registry::cell_of(id) == cell);
    }
    REQUIRE_FALSE(region_registry::cell_of(void_region));

    const region_registry islands{region_rule::home_island};
    REQUIRE(islands.describe(region_registry::id_of({0, 0})).kind == region_kind::island);
    REQUIRE(islands.kind_of({1, 0}) == region_kind::empty);
    REQUIRE(islands.describe(void_region).kind == region_kind::empty);

    const region_registry land{region_rule::seamless_land};
    REQUIRE(land.describe(region_registry::id_of({3, -2})).kind == region_kind::land);
}

TEST_CASE(
    "the raster of a tile is deterministic and matches its field", "[world][regions]"
) {
    const region_layout layout{map_params(), region_rule::home_island};
    const region_layout same{map_params(), region_rule::home_island};
    for (const vec2i tile : {vec2i{0, 0}, vec2i{-1, 1}, vec2i{2, -3}}) {
        const auto raster = layout.raster(tile);
        REQUIRE(raster == same.raster(tile));
        REQUIRE(raster == layout.field(tile).raster());
    }
    const auto home = layout.raster({0, 0});
    REQUIRE(home.at(0, 0) == region_registry::id_of({0, 0}));
}

TEST_CASE(
    "outside the 64 by 64 tile world every cell is void", "[world][regions]"
) {
    const region_layout layout{map_params(), region_rule::seamless_land};
    const auto outside = layout.raster({world_tile_max + 1, 0});
    REQUIRE(std::ranges::all_of(outside.cells, [](auto id) { return id == void_region; }));
    const auto inside = layout.raster({world_tile_max, 0});
    REQUIRE(std::ranges::none_of(inside.cells, [](auto id) { return id == void_region; }));

    const auto field   = layout.field({world_tile_max, 0});
    const float64 edge = static_cast<float64>((world_tile_max + 1) * tile_side_voxels);
    REQUIRE(field.edge_distance(edge - 200.0, 100.0) > 100.0);
    REQUIRE(field.edge_distance(edge - 2.0, 100.0) < 8.0);
    REQUIRE(field.edge_distance(edge + 40.0, 100.0) < 0.0);
}

TEST_CASE(
    "the edge distance agrees across a tile seam", "[world][regions]"
) {
    const region_layout layout{map_params(), region_rule::home_island};
    const auto left  = layout.field({0, 0});
    const auto right = layout.field({1, 0});
    const auto seam  = static_cast<float64>(tile_side_voxels);
    for (float64 z = 4.0; z < static_cast<float64>(tile_side_voxels); z += 37.0) {
        for (const float64 x : {seam - 40.0, seam - 0.5, seam + 0.5, seam + 40.0}) {
            INFO("x " << x << " z " << z);
            REQUIRE(std::abs(left.edge_distance(x, z) - right.edge_distance(x, z)) < 1e-3);
        }
    }
}

TEST_CASE(
    "the home island keeps its outline through the region raster", "[world][regions]"
) {
    const region_map voronoi{map_params()};
    const region_layout layout{map_params(), region_rule::home_island};

    int64 old_area       = 0;
    int64 new_area       = 0;
    int64 disagree       = 0;
    constexpr int32 step = 8;
    for (int32 tz = -3; tz <= 2; ++tz) {
        for (int32 tx = -3; tx <= 2; ++tx) {
            const auto field = layout.field({tx, tz});
            for (int32 z = 0; z < tile_side_voxels; z += step) {
                for (int32 x = 0; x < tile_side_voxels; x += step) {
                    const auto wx     = static_cast<float64>((tx * tile_side_voxels) + x);
                    const auto wz     = static_cast<float64>((tz * tile_side_voxels) + z);
                    const auto before = voronoi.sample(wx, wz);
                    const float64 was =
                        region_map::is_home(before.cell) ? before.edge_distance : -1.0;
                    const float64 now = field.edge_distance(wx, wz);
                    old_area += was >= 0.0 ? 1 : 0;
                    new_area += now >= 0.0 ? 1 : 0;
                    if (std::abs(was) > region_cell_voxels * 2 && (was >= 0.0) != (now >= 0.0)) {
                        ++disagree;
                    }
                }
            }
        }
    }
    INFO("area before " << old_area << ", after " << new_area << ", disagree " << disagree);
    REQUIRE(old_area > 1000);
    REQUIRE(std::abs(new_area - old_area) * 20 < old_area);
    REQUIRE(disagree == 0);
}

TEST_CASE(
    "the generator lays nothing past the edge of the world", "[world][regions]"
) {
    terrain_params p{};
    p.island = false;
    const overworld_tile_builder gen{p};
    const int32 edge = (world_tile_max + 1) * tile_side_voxels;
    REQUIRE(gen.relief().surface_height_at(edge - 300, 0).has_value());
    REQUIRE_FALSE(gen.relief().surface_height_at(edge + 40, 0).has_value());
    REQUIRE_FALSE(
        gen.relief().surface_height_at(0, (world_tile_min * tile_side_voxels) - 40).has_value()
    );
    const overworld_layout layout{std::make_shared<const relief_noise>(p)};
    const auto raster = layout.raster_of({-1, 2});
    REQUIRE(
        raster == static_cast<const vw::ecs::world_layout&>(layout).world_layout::raster_of({-1, 2})
    );
    REQUIRE(raster.at(region_raster_side / 2, 0) != void_region);
}
