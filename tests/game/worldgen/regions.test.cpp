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
using ::vw::content::region_id;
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

auto connected_areas(
    const region_layout& layout, int32 half_tiles, bool full
) -> std::map<region_id, std::size_t> {
    const int32 side = 2 * half_tiles * region_raster_side;
    std::vector<region_id> ids(static_cast<std::size_t>(side * side));
    for (int32 z = -half_tiles; z < half_tiles; ++z) {
        for (int32 x = -half_tiles; x < half_tiles; ++x) {
            const auto raster = layout.raster({x, z});
            for (int32 line = 0; line < region_raster_side; ++line) {
                const int32 start = ((z + half_tiles) * region_raster_side + line) * side +
                    (x + half_tiles) * region_raster_side;
                std::copy_n(
                    raster.cells.data() + line * region_raster_side,
                    region_raster_side,
                    ids.data() + start
                );
            }
        }
    }

    const auto land = static_cast<std::size_t>(std::ranges::count_if(ids, [](region_id id) {
        return id != void_region;
    }));
    std::vector<int32> queue;
    const auto walk = [&](int32 start, bool whole_land) {
        const auto id = ids[start];
        queue.clear();
        queue.push_back(start);
        ids[start] = void_region;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const int32 at = queue[i];
            for (const int32 offset : {-side, -1, 1, side}) {
                const int32 next = at + offset;
                if (next < 0 || next >= side * side || ids[next] == void_region ||
                    (!whole_land && ids[next] != id)) {
                    continue;
                }
                if (std::abs(offset) == 1 && next / side != at / side) {
                    continue;
                }
                ids[next] = void_region;
                queue.push_back(next);
            }
        }
    };
    if (full) {
        REQUIRE(land == ids.size());
    } else {
        const auto original = ids;
        walk((side / 2) * side + side / 2, true);
        REQUIRE(queue.size() == land);
        ids = original;
    }

    std::map<region_id, std::size_t> areas;
    for (int32 at = 0; at < side * side; ++at) {
        const auto id = ids[at];
        if (id == void_region) {
            continue;
        }
        INFO("region " << id << " at " << at % side << ", " << at / side);
        REQUIRE_FALSE(areas.contains(id));
        walk(at, false);
        areas.emplace(id, queue.size());
        const auto cell = region_registry::cell_of(id);
        REQUIRE(cell.has_value());
        const auto [x, z] = layout.map().site_of(*cell);
        REQUIRE(layout.region_at(std::lround(x), std::lround(z)) == id);
    }
    return areas;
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

TEST_CASE(
    "prototype regions grow from their centres and stay connected at every radius",
    "[world][regions]"
) {
    for (const uint32 seed : {0U, 42U, 0xFFFF'FFFFU}) {
        auto p = prototype_terrain();
        if (seed != 42) {
            p.region_spacing_voxels = seed == 0 ? 256.0F : 411.5F;
            p.region_stretch        = 1.0F;
            p.region_jitter         = 0.45F;
            p.region_warp_frequency = seed == 0 ? 0.02F : 0.0005F;
            p.region_warp_voxels    = 200.0F;
        }
        std::map<region_id, std::size_t> previous;
        for (const int32 radius : {0, 1, 2}) {
            INFO("seed " << seed << " radius " << radius);
            const relief_noise relief{
                p, {.seed = seed, .region_radius = radius, .prototype = true}
            };
            auto areas      = connected_areas(relief.get_regions(), 4, false);
            const auto side = static_cast<std::size_t>(2 * radius + 1);
            REQUIRE(areas.size() == side * side);
            for (const auto& [id, area] : previous) {
                REQUIRE(areas.at(id) == area);
            }
            previous = std::move(areas);
        }
        const auto [small, large] = std::ranges::minmax_element(
            previous, {}, [](const auto& entry) { return entry.second; }
        );
        REQUIRE(small->second >= 12 * 12);
        REQUIRE(large->second > small->second);
        if (p.region_spacing_voxels > 256.0F) {
            REQUIRE(large->second > small->second * 2);
        }
    }
}

TEST_CASE(
    "prototype regions always own a 192 voxel square even at the last world cell",
    "[world][regions]"
) {
    for (const float32 spacing : {256.0F, 258.42F, 640.0F}) {
        auto params                  = prototype_terrain();
        params.region_spacing_voxels = spacing;
        params.region_jitter         = 0.45F;
        params.region_warp_voxels    = 200.0F;
        params.region_warp_frequency = 0.02F;
        params.region_stretch        = 1.0F;
        const relief_noise relief{
            params, {.seed = 13, .region_radius = std::nullopt, .prototype = true}
        };
        const auto& layout = relief.get_regions();
        const int32 outer  = spacing == 640.0F ? 25 : 63;
        for (const int32 x : {-outer, -1, 0, 1, outer}) {
            for (const int32 z : {-outer, -1, 0, 1, outer}) {
                INFO("spacing " << spacing << " cell " << x << ", " << z);
                const vec2i cell{x, z};
                const auto id     = region_registry::id_of(cell);
                const auto anchor = layout.map().anchor_of(cell);
                REQUIRE(anchor.x % region_cell_voxels == 0);
                REQUIRE(anchor.y % region_cell_voxels == 0);
                for (int32 dz = -96; dz < 96; dz += region_cell_voxels) {
                    for (int32 dx = -96; dx < 96; dx += region_cell_voxels) {
                        REQUIRE(layout.region_at(anchor.x + dx, anchor.y + dz) == id);
                    }
                }
                REQUIRE(layout.region_at(anchor.x + 95, anchor.y + 95) == id);
                if (spacing == 258.42F && x == outer) {
                    REQUIRE(anchor.x + 96 == (world_tile_max + 1) * tile_side_voxels);
                }
            }
        }
    }
}

TEST_CASE(
    "prototype regions stay connected across the clipped edges of the full world",
    "[world][regions]"
) {
    auto params                  = prototype_terrain();
    params.region_spacing_voxels = 3777.5F;
    params.region_jitter         = 0.45F;
    params.region_warp_voxels    = 200.0F;
    params.region_warp_frequency = 0.02F;
    params.region_stretch        = 1.0F;
    const relief_noise relief{
        params, {.seed = 59, .region_radius = std::nullopt, .prototype = true}
    };
    const auto& layout = relief.get_regions();
    const auto areas   = connected_areas(layout, world_tile_max + 1, true);
    REQUIRE(areas.size() == 49);
    const int32 edge = (world_tile_max + 1) * tile_side_voxels;
    REQUIRE(layout.region_at(edge, 0) == void_region);
    REQUIRE(layout.region_at(-edge - 1, 0) == void_region);
    REQUIRE(layout.region_at(0, edge) == void_region);
    REQUIRE(layout.region_at(0, -edge - 1) == void_region);
}

TEST_CASE(
    "prototype point, raster and field queries share a partition in either tile order",
    "[world][regions]"
) {
    auto params = prototype_terrain();
    const world_settings settings{.seed = 17, .region_radius = 1, .prototype = true};
    const relief_noise forward{params, settings};
    const relief_noise backward{params, settings};
    const auto& layout = forward.get_regions();
    for (int32 i = -3; i <= 3; ++i) {
        static_cast<void>(backward.region_field_of({-i, i}));
    }
    for (int32 i = -3; i <= 3; ++i) {
        const vec2i tile{i, -i};
        const auto raster = layout.raster(tile);
        const auto field  = backward.region_field_of(tile);
        REQUIRE(raster == field->raster());
        REQUIRE(field->ids == layout.field(tile).ids);
        for (int32 z = 0; z < region_raster_side; z += 3) {
            for (int32 x = 0; x < region_raster_side; x += 3) {
                const vec2i at = tile * tile_side_voxels + vec2i{x, z} * region_cell_voxels;
                const auto id  = raster.at(x, z);
                REQUIRE(layout.region_at(at.x, at.y) == id);
                REQUIRE(layout.region_at(at.x + 15, at.y + 15) == id);
                if (id != void_region) {
                    REQUIRE(layout.map().cell_at(at.x, at.y) == *region_registry::cell_of(id));
                }
            }
        }
    }
    REQUIRE(layout.map().sample(0, 0).edge_distance > 0.0);
    params.region_stretch = 0.0F;
    const relief_noise rounder{params, settings};
    REQUIRE(layout.raster({0, 0}) != rounder.get_regions().raster({0, 0}));
}

TEST_CASE(
    "prototype spacing stays within the supported grid even for direct inputs", "[world][regions]"
) {
    for (const float64 spacing : {0.0, 1.0, std::numeric_limits<float64>::quiet_NaN()}) {
        const vw::game::region_map map{{.spacing_voxels = spacing, .prototype = true}};
        CHECK(map.get_params().spacing_voxels == 256.0);
        CHECK(map.cell_at(0, 0) == vec2i{});
    }
}
