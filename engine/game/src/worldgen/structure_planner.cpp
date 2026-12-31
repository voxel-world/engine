module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;

namespace vw::game {

namespace {

using ::vw::content::region_plan;
using ::vw::content::tile_floor_div;

struct placement_rules {
    std::string_view kind;
    vec2i half_size;
    int32 blend;
    int32 variation;
    int32 attempts;
};

struct structure_site {
    vec2i position;
    int32 level;
};

constexpr placement_rules altar{altar_object, {7, 7}, 12, 0, 1};
constexpr placement_rules shrine{shrine_object, {10, 10}, 10, 8, 48};
constexpr placement_rules finale{finale_object, {19, 19}, 14, 12, 48};
constexpr placement_rules graveyard{graveyard_object, {9, 8}, 8, 5, 12};
constexpr placement_rules ruins{ruins_object, {9, 9}, 8, 7, 12};
constexpr vec2i dungeon_half{dungeon_layout::half_width, dungeon_layout::half_length};
constexpr placement_rules active{dungeon_object, dungeon_half, 16, 20, 96};
constexpr placement_rules dormant{dungeon_site_object, dungeon_half, 16, 20, 96};

auto placement_at(
    const relief_noise& relief, const region_plan& plan, vec2i at, const placement_rules& rules
) -> std::optional<structure_site> {
    const vec2i margin{rules.blend};
    const vec2i low  = at - rules.half_size - margin;
    const vec2i high = at + rules.half_size + margin;
    for (const auto& other : plan.objects) {
        const auto& box            = other.bounds;
        constexpr int32 separation = 20;
        if (low.x <= box.high.x + separation && low.y <= box.high.z + separation &&
            high.x >= box.low.x - separation && high.y >= box.low.z - separation) {
            return std::nullopt;
        }
    }

    constexpr int32 side = ::vw::content::tile_side_voxels;
    constexpr int32 cell = ::vw::content::region_cell_voxels;
    const auto raster =
        relief.region_field_of({tile_floor_div(at.x, side), tile_floor_div(at.y, side)});
    for (int32 z = tile_floor_div(low.y, cell); z <= tile_floor_div(high.y, cell); ++z) {
        for (int32 x = tile_floor_div(low.x, cell); x <= tile_floor_div(high.x, cell); ++x) {
            if (raster->region_at(x * cell, z * cell) != plan.region) {
                return std::nullopt;
            }
        }
    }

    const auto surface = relief.surface_height_at(at.x, at.y);
    if (!surface) {
        return std::nullopt;
    }
    int32 level = *surface;
    if (rules.variation > 0) {
        int32 bottom = level;
        int32 top    = level;
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) {
                    continue;
                }
                const auto y = relief.surface_height_at(
                    at.x + dx * rules.half_size.x, at.y + dz * rules.half_size.y
                );
                if (!y) {
                    return std::nullopt;
                }
                top    = std::max(top, *y);
                bottom = std::min(bottom, *y);
                if (top - bottom > rules.variation) {
                    return std::nullopt;
                }
            }
        }
        level = std::midpoint(bottom, top);
    }
    constexpr int32 max_y =
        ((::vw::content::world_chunk_max_y + 1) * ::vw::content::stored_chunk_side) - 1;
    if (level - (2 * dungeon_layout::floor_drop) <= relief.params().world_bottom_y ||
        level + 10 > max_y) {
        return std::nullopt;
    }
    return structure_site{.position = at, .level = level};
}

auto occupy_site(
    region_plan& plan, const placement_rules& rules, structure_site site, uint64 seed
) -> void {
    const vec2i at   = site.position;
    const vec2i half = rules.half_size;
    const vec3i base{at.x, site.level, at.y};
    const bool reserved = rules.kind == dungeon_site_object;
    const auto bounds   = reserved || rules.kind == dungeon_object ?
          dungeon_bounds(base + vec3i{0, 1, 0}) :
          ::vw::content::plan_box{
              .low = base - vec3i{half.x, 0, half.y}, .high = base + vec3i{half.x, 10, half.y}
        };
    plan.objects.push_back({.kind = std::string{rules.kind}, .seed = seed, .bounds = bounds});
    const vec2i flat = reserved ? vec2i{8} : half;
    plan.ground.push_back(
        {.low = at - flat, .high = at + flat, .level = site.level, .blend = rules.blend}
    );
}

}  // namespace

structure_planner::structure_planner(
    const relief_noise& relief
)
    : relief_{&relief} {}

auto structure_planner::plan(
    region_plan& plan
) const -> uint32 {
    const auto cell = region_registry::cell_of(plan.region);
    if (!cell) {
        return 0;
    }
    const auto& map   = relief_->get_regions().map();
    const auto [x, z] = map.site_of(*cell);
    const vec2i centre{static_cast<int32>(std::lround(x)), static_cast<int32>(std::lround(z))};
    const int32 reach = static_cast<int32>(map.get_params().spacing_voxels * 0.45);
    const uint32 seed = relief_->settings().seed;
    std::minstd_rand dice{(seed ^ (static_cast<uint32>(plan.region) * 0x9E3779B9U)) | 1U};
    const auto offset = [&]() -> int32 {
        return static_cast<int32>(dice() % static_cast<uint32>((2 * reach) + 1)) - reach;
    };

    uint32 rejected  = 0;
    const auto place = [&](const placement_rules& rules) {
        for (int32 attempt = 0; attempt < rules.attempts; ++attempt) {
            const vec2i at = attempt == 0 ? centre : centre + vec2i{offset(), offset()};
            if (auto found = placement_at(*relief_, plan, at, rules)) {
                const uint64 upper = static_cast<uint64>(dice()) << 32U;
                occupy_site(plan, rules, *found, upper | dice());
                return;
            }
            ++rejected;
        }
    };

    if (region_map::is_home(*cell)) {
        place(altar);
        place(active);
        place(shrine);
    } else {
        constexpr std::array neighbours{
            vec2i{0, -1},
            vec2i{1, -1},
            vec2i{1, 0},
            vec2i{1, 1},
            vec2i{0, 1},
            vec2i{-1, 1},
            vec2i{-1, 0},
            vec2i{-1, -1}
        };
        const auto found = std::ranges::find(neighbours, *cell);
        if (found != neighbours.end()) {
            const auto index = static_cast<uint32>(found - neighbours.begin());
            const auto role  = (index + (seed % 4U) * 2U) % 8U;
            if (role == 0) {
                place(active);
            } else if (role == 4) {
                place(finale);
            } else if (role == 1 || role == 3 || role == 5 || role == 7) {
                place(dormant);
            }
        }
    }
    place(ruins);
    if (dice() % 3U != 0) {
        place(graveyard);
    }
    return rejected;
}

}  // namespace vw::game
