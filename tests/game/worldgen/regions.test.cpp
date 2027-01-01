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

struct region_rasters {
    int32 stride;
    std::vector<region_id> primary;
    std::vector<region_id> owners;
};

auto observe(
    const region_layout& layout, int32 half_tiles
) -> region_rasters {
    const int32 stride = 2 * half_tiles * region_raster_side + 2;
    const auto count   = static_cast<std::size_t>(stride * stride);
    region_rasters result{stride, std::vector<region_id>(count), std::vector<region_id>(count)};
    std::vector<region_id> ownership(std::numeric_limits<region_id>::max() + 1U);
    for (const auto& cell : layout.cells()) {
        REQUIRE(cell.id != void_region);
        REQUIRE(cell.owner != void_region);
        ownership[cell.id] = cell.owner;
    }

    const bool full      = half_tiles == world_tile_max + 1;
    const auto* owner_of = ownership.data();
    for (int32 tz = -half_tiles; tz < half_tiles; ++tz) {
        for (int32 tx = -half_tiles; tx < half_tiles; ++tx) {
            const auto raster = layout.raster({tx, tz});
            for (int32 z = 0; z < region_raster_side; ++z) {
                const int32 row   = (tz + half_tiles) * region_raster_side + z + 1;
                const int32 start = row * stride + (tx + half_tiles) * region_raster_side + 1;
                const auto* ids   = raster.cells.data() + z * region_raster_side;
                auto* primary     = result.primary.data() + start;
                std::copy_n(ids, region_raster_side, result.owners.data() + start);
                const int32 wz = tz * tile_side_voxels + z * region_cell_voxels;
                for (int32 x = 0; x < region_raster_side; ++x) {
                    const int32 wx = tx * tile_side_voxels + x * region_cell_voxels;
                    primary[x]     = layout.primary_at(wx, wz);
                    if (owner_of[primary[x]] != ids[x] ||
                        (primary[x] != void_region && ids[x] == void_region) ||
                        (full && ids[x] == void_region)) {
                        FAIL(
                            "invalid ownership at "
                            << wx << ", " << wz << " primary " << primary[x] << " owner " << ids[x]
                        );
                    }
                }
            }
        }
    }
    return result;
}

struct region_measurement {
    uint32 area = 0;
    std::set<region_id> neighbours;
};

auto measure(
    std::vector<region_id> raster, int32 stride, bool borders
) -> std::map<region_id, region_measurement> {
    std::map<region_id, region_measurement> result;
    std::vector<int32> queue;
    auto* ids = raster.data();
    for (int32 start = 0; start < stride * stride; ++start) {
        const auto id = ids[start];
        if (id == void_region) {
            continue;
        }
        INFO("region " << id << " at " << start % stride << ", " << start / stride);
        auto& current = result[id];
        REQUIRE(current.area == 0);
        queue.clear();
        queue.push_back(start);
        ids[start] = void_region;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const int32 at = queue[i];
            for (const int32 offset : {-stride, -1, 1, stride}) {
                const int32 next = at + offset;
                const auto other = ids[next];
                if (other == id) {
                    ids[next] = void_region;
                    queue.push_back(next);
                } else if (borders && other != void_region &&
                           current.neighbours.insert(other).second) {
                    result[other].neighbours.insert(id);
                }
            }
        }
        current.area = static_cast<uint32>(queue.size());
    }
    return result;
}

auto check_core(
    const region_cell& cell, const region_rasters& pixels
) -> void {
    constexpr int32 half = 96;
    const auto index     = [&](int32 v) {
        return content::tile_floor_div(v, region_cell_voxels) + pixels.stride / 2;
    };
    const vec2i low{index(cell.centre.x - half), index(cell.centre.y - half)};
    const vec2i high{index(cell.centre.x + half - 1), index(cell.centre.y + half - 1)};
    REQUIRE(std::min(low.x, low.y) > 0);
    REQUIRE(std::max(high.x, high.y) < pixels.stride - 1);
    for (int32 z = low.y; z <= high.y; ++z) {
        for (int32 x = low.x; x <= high.x; ++x) {
            if (pixels.primary[z * pixels.stride + x] != cell.id) {
                FAIL("primary " << cell.id << " lost its protected square at " << x << ", " << z);
            }
        }
    }
}

struct merge_counts {
    int32 same_ring  = 0;
    int32 cross_ring = 0;
};

auto check_regions(
    const region_layout& layout, const region_rasters& pixels, int32 merge_limit
) -> merge_counts {
    const auto primary = measure(pixels.primary, pixels.stride, false);
    const auto owners  = measure(pixels.owners, pixels.stride, true);
    REQUIRE(primary.size() == layout.cells().size());
    REQUIRE(owners.size() == layout.regions().size());
    REQUIRE_FALSE(layout.info(void_region));
    REQUIRE_FALSE(layout.cell_info(void_region));
    REQUIRE_FALSE(layout.cell_info(region_address{-1, 0}));
    REQUIRE_FALSE(layout.cell_info(region_address{0, 1}));
    REQUIRE_FALSE(layout.cell_info(region_address{127, 4096}));

    const auto home = region_registry::id_of({0, 0});
    REQUIRE(layout.primary_at(0, 0) == home);
    REQUIRE(layout.region_at(0, 0) == home);
    REQUIRE(layout.cell_info(home));
    REQUIRE(layout.cell_info(home)->centre == vec2i{});
    REQUIRE(layout.cell_info(home)->address == region_address{});
    REQUIRE(layout.info(home));
    REQUIRE(layout.info(home)->members == std::vector<region_id>{home});

    std::set<region_address> addresses;
    for (const auto& cell : layout.cells()) {
        INFO("primary " << cell.id);
        REQUIRE(addresses.insert(cell.address).second);
        REQUIRE((cell.address.ring == 0) == (cell.id == home));
        REQUIRE(cell.address.ring >= 0);
        REQUIRE(cell.address.sector >= 0);
        REQUIRE(layout.cell_info(cell.id));
        REQUIRE(layout.cell_info(cell.address) == &cell);
        REQUIRE(layout.cell_info(cell.id)->address == cell.address);
        REQUIRE(layout.cell_info(cell.id)->owner == cell.owner);
        REQUIRE(primary.at(cell.id).area == cell.area);
        REQUIRE(layout.info(cell.owner));
        if (cell.id != cell.owner) {
            REQUIRE_FALSE(layout.info(cell.id));
        }
        check_core(cell, pixels);
    }

    std::set<region_id> members;
    merge_counts merged;
    for (const auto& region : layout.regions()) {
        INFO("owner " << region.id);
        REQUIRE(layout.info(region.id));
        REQUIRE(layout.info(region.id)->address == region.address);
        REQUIRE(layout.cell_info(region.id));
        REQUIRE(layout.cell_info(region.id)->address == region.address);
        REQUIRE_FALSE(region.members.empty());
        REQUIRE(region.members.size() <= static_cast<std::size_t>(merge_limit));
        REQUIRE(region.members.size() <= 3);
        int32 first      = std::numeric_limits<int32>::max();
        int32 last       = 0;
        uint32 area      = 0;
        float64 weighted = 0.0;
        for (const auto id : region.members) {
            REQUIRE(members.insert(id).second);
            const auto* cell = layout.cell_info(id);
            REQUIRE(cell);
            REQUIRE(cell->owner == region.id);
            REQUIRE(region.address <= cell->address);
            first = std::min(first, cell->address.ring);
            last  = std::max(last, cell->address.ring);
            area += cell->area;
            weighted += static_cast<float64>(cell->address.ring) * cell->area;
        }
        REQUIRE(region.address.ring == first);
        REQUIRE(last - first <= 1);
        REQUIRE(region.area == area);
        REQUIRE(owners.at(region.id).area == area);
        REQUIRE(std::abs(region.difficulty - weighted / area) < 1e-10);
        if (region.members.size() > 1) {
            if (first == last) {
                ++merged.same_ring;
            } else {
                ++merged.cross_ring;
            }
        }
        const std::set<region_id> neighbours(region.neighbours.begin(), region.neighbours.end());
        REQUIRE(neighbours.size() == region.neighbours.size());
        REQUIRE(neighbours == owners.at(region.id).neighbours);
    }
    REQUIRE(members.size() == layout.cells().size());

    std::set<region_id> visited{home};
    std::vector<region_id> queue{home};
    for (std::size_t i = 0; i < queue.size(); ++i) {
        for (const auto next : owners.at(queue[i]).neighbours) {
            if (visited.insert(next).second) {
                queue.push_back(next);
            }
        }
    }
    REQUIRE(visited.size() == owners.size());
    return merged;
}

auto check_radius(
    const region_layout& larger,
    const region_rasters& original,
    const region_layout& smaller,
    const region_rasters& reduced,
    int32 radius
) -> void {
    std::vector<uint8> visible(std::numeric_limits<region_id>::max() + 1U);
    std::size_t count = 0;
    for (const auto& region : larger.regions()) {
        const auto* shown   = smaller.info(region.id);
        const bool included = region.address.ring <= radius;
        REQUIRE((shown != nullptr) == included);
        for (const auto member : region.members) {
            const auto* cell = smaller.cell_info(member);
            REQUIRE((cell != nullptr) == included);
            if (cell) {
                const auto* original_cell = larger.cell_info(member);
                REQUIRE(original_cell);
                REQUIRE(cell->owner == region.id);
                REQUIRE(region.address <= cell->address);
                REQUIRE(cell->address == original_cell->address);
                REQUIRE(cell->centre == original_cell->centre);
                REQUIRE(cell->area == original_cell->area);
            }
        }
        if (shown) {
            ++count;
            visible[region.id] = 1;
            REQUIRE(shown->address == region.address);
            REQUIRE(shown->members == region.members);
            REQUIRE(shown->difficulty == region.difficulty);
            REQUIRE(shown->area == region.area);
        }
    }
    REQUIRE(smaller.regions().size() == count);
    REQUIRE(reduced.stride == original.stride);
    const auto* present = visible.data();
    for (std::size_t i = 0; i < original.owners.size(); ++i) {
        const auto id = original.owners[i];
        if (reduced.owners[i] != (present[id] ? id : void_region) ||
            reduced.primary[i] != (present[id] ? original.primary[i] : void_region)) {
            FAIL("radius " << radius << " changed territory at raster index " << i);
        }
    }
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
    "the first ring of a merged region controls its entire territory at every radius",
    "[world][regions]"
) {
    auto params                    = prototype_terrain();
    params.region_spacing_voxels   = 411.5F;
    params.region_warp_frequency   = 0.0005F;
    params.region_count_variation  = 1.0F;
    params.region_merge_chance     = 1.0F;
    params.region_cross_ring_merge = 1.0F;
    params.region_merge_limit      = 3;
    constexpr int32 half_tiles     = 7;
    const relief_noise larger{params, {.seed = 42, .region_radius = 3, .prototype = true}};
    const auto& layout  = larger.get_regions();
    const auto original = observe(layout, half_tiles);
    const auto merged   = check_regions(layout, original, params.region_merge_limit);
    REQUIRE(merged.cross_ring > 0);
    for (const int32 radius : {0, 1, 2}) {
        INFO("radius " << radius);
        const relief_noise limited{
            params, {.seed = 42, .region_radius = radius, .prototype = true}
        };
        const auto& smaller = limited.get_regions();
        const auto reduced  = observe(smaller, half_tiles);
        check_regions(smaller, reduced, params.region_merge_limit);
        check_radius(layout, original, smaller, reduced, radius);
        if (radius == 0) {
            REQUIRE(smaller.regions().size() == 1);
            REQUIRE(smaller.cells().size() == 1);
        }
    }
}

TEST_CASE(
    "prototype merge probabilities and group size respect actual primary borders",
    "[world][regions]"
) {
    auto params                    = prototype_terrain();
    params.region_spacing_voxels   = 256.0F;
    params.region_ring_density     = 7.0F;
    params.region_count_variation  = 1.0F;
    params.region_jitter           = 0.45F;
    params.region_radial_jitter    = 0.45F;
    params.region_stretch          = 1.0F;
    params.region_size_variation   = 1.0F;
    params.region_bend             = 1.0F;
    params.region_warp_frequency   = 0.02F;
    params.region_warp_voxels      = 200.0F;
    params.region_merge_chance     = 0.0F;
    params.region_cross_ring_merge = 1.0F;
    constexpr world_settings settings{.seed = 0, .region_radius = 3, .prototype = true};
    constexpr int32 half_tiles = 5;
    const relief_noise separate{params, settings};
    const auto& layout  = separate.get_regions();
    const auto original = observe(layout, half_tiles);
    check_regions(layout, original, 1);
    REQUIRE(layout.regions().size() == layout.cells().size());

    params.region_merge_chance     = 1.0F;
    params.region_cross_ring_merge = 0.0F;
    params.region_merge_limit      = 2;
    const relief_noise pairs{params, settings};
    const auto paired = observe(pairs.get_regions(), half_tiles);
    const auto merged = check_regions(pairs.get_regions(), paired, params.region_merge_limit);
    REQUIRE(merged.same_ring > 0);
    REQUIRE(merged.cross_ring == 0);
    REQUIRE(std::ranges::equal(paired.primary, original.primary));

    params.region_cross_ring_merge = 1.0F;
    params.region_merge_limit      = 1;
    const relief_noise singles{params, settings};
    const auto unmerged = observe(singles.get_regions(), half_tiles);
    check_regions(singles.get_regions(), unmerged, 1);
    REQUIRE(std::ranges::equal(unmerged.primary, original.primary));
    REQUIRE(std::ranges::equal(unmerged.owners, original.owners));
}

TEST_CASE(
    "primary and merged regions cover the full world through its corners", "[world][regions]"
) {
    auto params                  = prototype_terrain();
    params.region_spacing_voxels = 3777.5F;
    params.region_ring_density   = 5.0F;
    params.region_jitter         = 0.45F;
    params.region_radial_jitter  = 0.45F;
    params.region_warp_voxels    = 0.0F;
    params.region_stretch        = 1.0F;
    params.region_merge_chance   = 1.0F;
    const relief_noise relief{
        params, {.seed = 59, .region_radius = std::nullopt, .prototype = true}
    };
    const auto& layout = relief.get_regions();
    const auto pixels  = observe(layout, world_tile_max + 1);
    check_regions(layout, pixels, params.region_merge_limit);
    constexpr int32 edge = (world_tile_max + 1) * tile_side_voxels;
    for (const int32 x : {-edge - 1, -edge, edge - 1, edge}) {
        for (const int32 z : {-edge - 1, -edge, edge - 1, edge}) {
            const bool inside = x >= -edge && x < edge && z >= -edge && z < edge;
            REQUIRE((layout.region_at(x, z) != void_region) == inside);
            REQUIRE((layout.primary_at(x, z) != void_region) == inside);
        }
    }
}

TEST_CASE(
    "seeded sectors agree across tiles, point queries and reverse field order", "[world][regions]"
) {
    auto params                   = prototype_terrain();
    params.region_merge_chance    = 0.0F;
    params.region_count_variation = 1.0F;
    constexpr world_settings settings{.seed = 17, .region_radius = 3, .prototype = true};
    const relief_noise forward{params, settings};
    const relief_noise backward{params, settings};
    const auto& layout = forward.get_regions();
    const auto sectors = [](const region_layout& regions) {
        std::map<int32, int32> counts;
        for (const auto& cell : regions.cells()) {
            ++counts[cell.address.ring];
        }
        return counts;
    };
    const auto by_ring = sectors(layout);
    REQUIRE(by_ring.size() == 4);
    REQUIRE(by_ring.at(0) == 1);
    REQUIRE(by_ring == sectors(backward.get_regions()));
    const relief_noise other{params, {.seed = 0xFFFF'FFFFU, .region_radius = 3, .prototype = true}};
    REQUIRE(by_ring != sectors(other.get_regions()));
    const auto [small, large] = std::ranges::minmax_element(layout.cells(), {}, &region_cell::area);
    REQUIRE(large->area > small->area * 2);
    for (int32 i = -4; i <= 4; ++i) {
        static_cast<void>(backward.region_field_of({-i, i}));
    }
    for (int32 i = -4; i <= 4; ++i) {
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
                REQUIRE(layout.primary_at(at.x, at.y) == layout.primary_at(at.x + 15, at.y + 15));
                REQUIRE(field->region_at(at.x, at.y) == id);
                if (id != void_region) {
                    REQUIRE(region_registry::cell_of(id) == layout.map().cell_at(at.x, at.y));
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
        const vw::game::region_map map{{.spacing_voxels = spacing, .prototype = true}, 0};
        CHECK(map.get_params().spacing_voxels == 256.0);
        CHECK(map.cell_at(0, 0) == vec2i{});
        const auto empty = map.cell_at(12000, 0);
        CHECK_FALSE(map.is_home(empty));
        CHECK(region_registry::id_of(empty) == void_region);
        CHECK(map.sample(12000, 0).cell == empty);
        const region_registry registry{0, map};
        CHECK(registry.kind_of(empty) == region_kind::empty);
    }
}

TEST_CASE(
    "local region rasters match the complete partition at remote windows", "[world][regions]"
) {
    auto params                    = prototype_terrain();
    params.region_spacing_voxels   = 315.5F;
    params.region_merge_chance     = 1.0F;
    params.region_cross_ring_merge = 1.0F;
    params.region_warp_voxels      = 200.0F;
    params.region_stretch          = 1.0F;
    params.region_bend             = 1.0F;
    constexpr world_settings settings{
        .seed = 4651, .region_radius = std::nullopt, .prototype = true
    };
    const relief_noise whole{params, settings};
    const auto& reference = whole.get_regions();
    for (const auto first : {vec2i{-32, 28}, vec2i{-2, -2}, vec2i{18, -9}, vec2i{28, -32}}) {
        const relief_noise part{params, settings};
        const auto& local = part.get_regions();
        local.prepare_raster(first, first + vec2i{3});
        for (int32 z = 0; z < 4; ++z) {
            for (int32 x = 0; x < 4; ++x) {
                const auto tile = first + vec2i{x, z};
                CAPTURE(tile.x, tile.y);
                REQUIRE(local.raster(tile) == reference.raster(tile));
                REQUIRE(local.field(tile).ids == reference.field(tile).ids);
                const auto pos = tile * tile_side_voxels;
                REQUIRE(local.primary_at(pos.x, pos.y) == reference.primary_at(pos.x, pos.y));
                REQUIRE(local.region_at(pos.x, pos.y) == reference.region_at(pos.x, pos.y));
            }
        }
    }
}
