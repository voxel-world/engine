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
        .seed           = world_settings{}.seed,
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

    const region_registry home{0};
    REQUIRE(home.describe(region_registry::id_of({0, 0})).kind == region_kind::land);
    REQUIRE(home.kind_of({1, 0}) == region_kind::empty);
    REQUIRE(home.describe(void_region).kind == region_kind::empty);

    const region_registry land{std::nullopt};
    REQUIRE(land.describe(region_registry::id_of({3, -2})).kind == region_kind::land);
}

TEST_CASE(
    "the raster of a tile is deterministic and matches its field", "[world][regions]"
) {
    const region_layout layout{map_params(), 0};
    const region_layout same{map_params(), 0};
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
    const region_layout layout{map_params(), std::nullopt};
    const auto outside = layout.raster({world_tile_max + 1, 0});
    REQUIRE(std::ranges::all_of(outside.cells, [](auto id) { return id == void_region; }));
    const auto inside = layout.raster({world_tile_max, 0});
    REQUIRE(std::ranges::none_of(inside.cells, [](auto id) { return id == void_region; }));

    const auto field = layout.field({world_tile_max, 0});
    const int32 edge = (world_tile_max + 1) * tile_side_voxels;
    REQUIRE(field.region_at(edge - 1, 100) != void_region);
    REQUIRE(field.region_at(edge, 100) == void_region);
    REQUIRE(field.region_at(edge + 40, 100) == void_region);
}

TEST_CASE(
    "the region field agrees across positive and negative tile seams", "[world][regions]"
) {
    const region_layout layout{map_params(), 1};
    for (const int32 tile : {-1, 0, 1}) {
        const auto left  = layout.field({tile - 1, 0});
        const auto right = layout.field({tile, 0});
        const int32 seam = tile * tile_side_voxels;
        for (int32 z = 4; z < tile_side_voxels; z += 37) {
            for (const int32 x : {seam - 40, seam - 1, seam, seam + 40}) {
                INFO("x " << x << " z " << z);
                REQUIRE(left.region_at(x, z) == right.region_at(x, z));
            }
        }
    }
}

TEST_CASE(
    "the home region keeps its outline through the region raster", "[world][regions]"
) {
    const region_map voronoi{map_params()};
    const region_layout layout{map_params(), 0};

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
                    const bool now =
                        field.region_at(static_cast<int32>(wx), static_cast<int32>(wz)) !=
                        void_region;
                    old_area += was >= 0.0 ? 1 : 0;
                    new_area += now ? 1 : 0;
                    if (std::abs(was) > region_cell_voxels * 2 && (was >= 0.0) != now) {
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
    const terrain_params p{};
    const world_settings all{.region_radius = std::nullopt};
    const overworld_tile_builder gen{p, all};
    const int32 edge = (world_tile_max + 1) * tile_side_voxels;
    REQUIRE(gen.relief().surface_height_at(edge - 300, 0).has_value());
    REQUIRE_FALSE(gen.relief().surface_height_at(edge + 40, 0).has_value());
    REQUIRE_FALSE(
        gen.relief().surface_height_at(0, (world_tile_min * tile_side_voxels) - 40).has_value()
    );
    const overworld_layout layout{std::make_shared<const relief_noise>(p, all)};
    const auto raster = layout.raster_of({-1, 2});
    REQUIRE(
        raster == static_cast<const vw::ecs::world_layout&>(layout).world_layout::raster_of({-1, 2})
    );
    REQUIRE(raster.at(region_raster_side / 2, 0) != void_region);
}

TEST_CASE(
    "a region radius keeps whole rings and leaves the shared terrain unchanged", "[world][regions]"
) {
    terrain_params p{};
    p.region_spacing_voxels = 640.0F;
    p.region_warp_voxels    = 32.0F;
    constexpr uint32 seed   = 92;
    const relief_noise full{p, {.seed = seed, .region_radius = std::nullopt}};
    const relief_noise other{p, {.seed = seed + 1, .region_radius = std::nullopt}};
    REQUIRE(full.get_regions().raster({0, 0}) != other.get_regions().raster({0, 0}));
    for (const int32 radius : {0, 1, 2}) {
        const relief_noise small{p, {.seed = seed, .region_radius = radius}};
        int32 present = 0;
        for (int32 z = -3; z <= 3; ++z) {
            for (int32 x = -3; x <= 3; ++x) {
                const vec2i cell{x, z};
                const auto [sx, sz] = full.get_regions().map().site_of(cell);
                const int32 wx      = static_cast<int32>(std::lround(sx));
                const int32 wz      = static_cast<int32>(std::lround(sz));
                INFO("radius " << radius << " cell " << x << " " << z);
                const auto id = region_registry::id_of(cell);
                REQUIRE(full.get_regions().region_at(wx, wz) == id);
                const auto shape = small.shape_at(wx, wz);
                if (std::abs(x) > radius || std::abs(z) > radius) {
                    REQUIRE(small.get_regions().region_at(wx, wz) == void_region);
                    REQUIRE(shape.is_void());
                    continue;
                }
                ++present;
                REQUIRE(small.get_regions().region_at(wx, wz) == id);
                const auto original = full.shape_at(wx, wz);
                REQUIRE_FALSE(shape.is_void());
                REQUIRE(shape.bottom == p.world_bottom_y);
                REQUIRE(shape.height == original.height);
                REQUIRE(shape.biome == original.biome);
            }
        }
        REQUIRE(present == (2 * radius + 1) * (2 * radius + 1));
    }
}

TEST_CASE(
    "the outer cliff stands on bedrock and leaves no stone on its void side", "[world][regions]"
) {
    terrain_params p{};
    p.plants                = false;
    p.region_spacing_voxels = 288.0F;
    p.region_jitter         = 0.0F;
    p.region_warp_voxels    = 0.0F;
    const overworld_tile_builder home{p};
    const overworld_tile_builder larger{p, {.region_radius = 1}};
    for (const int32 x : {-144, 143}) {
        const auto shape = home.relief().shape_at(x, 0);
        REQUIRE_FALSE(shape.is_void());
        REQUIRE(shape.bottom == p.world_bottom_y);
        REQUIRE(shape.height == larger.relief().shape_at(x, 0).height);
        REQUIRE(home.relief().surface_color_at(x, 0) == larger.relief().surface_color_at(x, 0));
    }
    for (const int32 x : {-145, 144}) {
        REQUIRE(home.relief().shape_at(x, 0).is_void());
        REQUIRE_FALSE(larger.relief().shape_at(x, 0).is_void());
    }
    for (const int32 step : {1, 2, 4, 8}) {
        constexpr int32 side = ::vw::content::stored_chunk_side;
        const int32 cx       = 144 / (side * step);
        const int32 cliff    = (144 / step) - (cx * side);
        terrain_context ctx{.cx = cx, .cz = 0, .voxels_per_cell = step};
        home.build_column(ctx);
        REQUIRE(ctx.solid.empty());
        REQUIRE_FALSE(ctx.chunks.empty());
        const auto bottom = ctx.chunks.back().voxels.read();
        REQUIRE_FALSE(bottom.voxel_at({cliff - 1, 0, 0}).is_empty());
        REQUIRE(bottom.voxel_at({cliff, 0, 0}).is_empty());
        for (const auto& chunk : ctx.chunks) {
            REQUIRE(chunk.voxels.read().voxel_at({cliff, 16, 0}).is_empty());
        }
    }
    terrain_context empty{.cx = 3, .cz = 0};
    home.build_column(empty);
    REQUIRE(empty.chunks.empty());
    REQUIRE(empty.solid.empty());
}
