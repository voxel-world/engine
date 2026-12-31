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

constexpr placement_rules altar{altar_object, {7, 7}, 12, 0, 1};
constexpr placement_rules shrine{shrine_object, {10, 10}, 10, 8, 48};
constexpr placement_rules finale{finale_object, {19, 19}, 14, 12, 48};
constexpr placement_rules graveyard{graveyard_object, {9, 8}, 8, 5, 12};
constexpr placement_rules ruins{ruins_object, {9, 9}, 8, 7, 12};

constexpr int32 max_y =
    ((::vw::content::world_chunk_max_y + 1) * ::vw::content::stored_chunk_side) - 1;
constexpr int32 entrance_blend = 6;
constexpr vec2i approach{7, 4};
constexpr vec2i landing{7, 12};
constexpr int32 roof = 3;

auto available(
    const relief_noise& relief,
    const region_plan& plan,
    vec2i low,
    vec2i high,
    int32 separation = 16
) -> bool {
    for (const auto& other : plan.objects) {
        const auto& box = other.bounds;
        if (low.x <= box.high.x + separation && low.y <= box.high.z + separation &&
            high.x >= box.low.x - separation && high.y >= box.low.z - separation) {
            return false;
        }
    }
    constexpr int32 side = ::vw::content::tile_side_voxels;
    constexpr int32 cell = ::vw::content::region_cell_voxels;
    const auto raster =
        relief.region_field_of({tile_floor_div(low.x, side), tile_floor_div(low.y, side)});
    for (int32 z = tile_floor_div(low.y, cell); z <= tile_floor_div(high.y, cell); ++z) {
        for (int32 x = tile_floor_div(low.x, cell); x <= tile_floor_div(high.x, cell); ++x) {
            if (raster->region_at(x * cell, z * cell) != plan.region) {
                return false;
            }
        }
    }
    return true;
}

auto reserve_dungeon(
    const relief_noise& relief, region_plan& plan, vec2i at, dungeon_spec spec, uint64 seed
) -> bool {
    spec.compact      = true;
    const vec2i half  = spec.half_size();
    const auto offset = spec.entrance_offset(seed);
    const vec2i door  = at + offset;
    const vec2i low{at.x - half.x, door.y - approach.y - entrance_blend};
    const vec2i high = at + half;
    if (!available(relief, plan, low, high, 0)) {
        return false;
    }

    const int32 outside = offset.x < 0 ? -1 : 1;
    const vec2i path    = door + vec2i{outside * 14, -3};
    const auto surface  = relief.surface_height_at(path.x, path.y);
    if (!surface) {
        return false;
    }
    int32 bottom = *surface;
    for (int32 z = door.y + landing.y + 1; z <= high.y; ++z) {
        for (int32 x = low.x; x <= high.x; ++x) {
            bottom = std::min(bottom, relief.shape_at(x, z).surface);
        }
    }
    constexpr int32 clearance = dungeon_layout::hall_height + roof;
    const auto level    = std::min(*surface, bottom + dungeon_spec::deepest_entry - clearance);
    const auto required = std::max(dungeon_layout::floor_drop, level - bottom + clearance);
    if (required <= spec.max_descent()) {
        spec.descent = required;
    } else {
        const auto laps = (required - dungeon_layout::floor_drop + dungeon_spec::lap_drop - 1) /
            dungeon_spec::lap_drop;
        spec.descent = dungeon_layout::floor_drop + laps * dungeon_spec::lap_drop;
    }
    auto object = pack_dungeon({at.x, level + 1, at.y}, seed, spec);
    if (object.bounds.low.y <= relief.params().world_bottom_y + relief.params().bedrock_thickness ||
        object.bounds.high.y > max_y) {
        return false;
    }
    plan.objects.push_back(std::move(object));
    plan.ground.push_back(
        {.low = door - approach, .high = door + landing, .level = level, .blend = entrance_blend}
    );
    const int32 corner = door.x - (spec.folded() ? outside * 18 : 0);
    plan.ground.push_back(
        {.low   = {std::min(door.x, corner) - 3, door.y + 3},
         .high  = {std::max(door.x, corner) + 3, door.y + 27},
         .level = level,
         .blend = entrance_blend}
    );
    plan.ground.push_back(
        {.low   = {std::min(door.x, path.x), path.y - 1},
         .high  = {std::max(door.x, path.x), path.y + 1},
         .level = level,
         .blend = 1}
    );
    return true;
}

auto pad_level(
    const relief_noise& relief, vec2i at, vec2i low, vec2i high, int32 variation
) -> std::optional<int32> {
    const auto surface = relief.surface_height_at(at.x, at.y);
    if (!surface) {
        return std::nullopt;
    }
    int32 bottom = *surface;
    int32 top    = *surface;
    if (variation > 0) {
        for (const int32 x : {low.x, at.x, high.x}) {
            for (const int32 z : {low.y, at.y, high.y}) {
                if (x == at.x && z == at.y) {
                    continue;
                }
                const auto y = relief.surface_height_at(x, z);
                if (!y) {
                    return std::nullopt;
                }
                top    = std::max(top, *y);
                bottom = std::min(bottom, *y);
                if (top - bottom > variation) {
                    return std::nullopt;
                }
            }
        }
    }
    const int32 level = std::midpoint(bottom, top);
    if (level <= relief.params().world_bottom_y || level + 10 > max_y) {
        return std::nullopt;
    }
    return level;
}

auto surface_at(
    const relief_noise& relief,
    region_plan& plan,
    vec2i at,
    const placement_rules& rules,
    uint64 seed
) -> bool {
    const vec2i low  = at - rules.half_size;
    const vec2i high = at + rules.half_size;
    if (!available(relief, plan, low - vec2i{rules.blend}, high + vec2i{rules.blend})) {
        return false;
    }
    const auto level = pad_level(relief, at, low, high, rules.variation);
    if (!level) {
        return false;
    }
    plan.objects.push_back(
        {.kind   = std::string{rules.kind},
         .seed   = seed,
         .bounds = {.low = {low.x, *level, low.y}, .high = {high.x, *level + 10, high.y}}}
    );
    plan.ground.push_back({.low = low, .high = high, .level = *level, .blend = rules.blend});
    return true;
}

auto first_descent(
    const relief_noise& relief, vec2i centre, vec2i entrance, int32 feet, const dungeon_spec& spec
) -> std::optional<int32> {
    const auto half = spec.half_size();
    const vec2i low{centre.x - half.x, entrance.y + landing.y + 1};
    const vec2i high   = centre + half;
    int32 descent      = dungeon_layout::floor_drop;
    const auto covered = [&](int32 x, int32 z) {
        const int32 surface = relief.shape_at(x, z).surface;
        descent = std::max(descent, feet + dungeon_layout::hall_height - 1 + roof - surface);
        if (descent > spec.max_descent()) {
            return false;
        }
        const int32 step = z - entrance.y - 3;
        return std::abs(x - entrance.x) > 3 || step > spec.max_descent() ||
            feet - step + dungeon_layout::passage_height - 1 + roof <= surface;
    };
    constexpr int32 stride = 8;
    for (const int32 step : {stride, 1}) {
        for (int32 z = low.y; z <= high.y; z += step) {
            for (int32 x = low.x; x <= high.x; x += step) {
                if (!covered(x, z)) {
                    return std::nullopt;
                }
            }
        }
    }
    return descent;
}

auto dungeon_at(
    const relief_noise& relief, region_plan& plan, vec2i at, dungeon_spec spec, uint64 seed
) -> bool {
    const vec2i reach = spec.half_size() + vec2i{entrance_blend};
    if (!available(relief, plan, at - reach, at + reach)) {
        return false;
    }
    const auto door  = at + spec.entrance_offset(seed);
    const auto low   = door - approach;
    const auto high  = door + landing;
    const auto level = pad_level(relief, door, low, high, spec.compact ? 16 : 9);
    if (!level) {
        return false;
    }
    const auto descent = first_descent(relief, at, door, *level + 1, spec);
    if (!descent) {
        return false;
    }
    spec.descent = *descent;
    auto object  = pack_dungeon({at.x, *level + 1, at.y}, seed, spec);
    if (object.bounds.low.y <= relief.params().world_bottom_y + relief.params().bedrock_thickness) {
        return false;
    }
    plan.objects.push_back(std::move(object));
    plan.ground.push_back({.low = low, .high = high, .level = *level, .blend = entrance_blend});
    return true;
}

class site_search {
public:
    site_search(
        const relief_noise& relief, region_plan& plan, vec2i cell
    )
        : relief_{relief}
        , plan_{plan}
        , cell_{cell}
        , dice_{(relief.settings().seed ^ (static_cast<uint32>(plan.region) * 0x9E3779B9U)) | 1U} {
        const auto& map    = relief.get_regions().map();
        const auto [x, z]  = map.site_of(cell);
        const auto spacing = map.get_params().spacing_voxels;
        site_   = {static_cast<int32>(std::lround(x)), static_cast<int32>(std::lround(z))};
        origin_ = map.anchor_of(cell);
        reach_  = static_cast<int32>(spacing * 0.49);
    }

    auto run() -> uint32 {
        const auto& params = relief_.params();
        const bool home    = region_map::is_home(cell_);
        constexpr std::array ends{vec2i{0, 1}, vec2i{1, 0}, vec2i{0, -1}, vec2i{-1, 0}};
        const bool terminal        = cell_ == ends[relief_.settings().seed % ends.size()];
        const auto initial_objects = plan_.objects.size();
        const auto initial_ground  = plan_.ground.size();
        if (home) {
            place_(altar);
        } else if (terminal) {
            place_(finale);
        }
        const auto minimum = std::clamp(params.dungeons_min, 1, 3);
        const auto maximum = std::clamp(params.dungeons_max, minimum, 3);
        const int32 count  = minimum + random_(maximum - minimum + 1);
        for (int32 index = 0; index < count; ++index) {
            if (!dungeon_(index)) {
                if (index < minimum) {
                    auto fallback = plan_;
                    fallback.objects.resize(initial_objects);
                    fallback.ground.resize(initial_ground);
                    if (reserve_(fallback, minimum, home, terminal)) {
                        plan_ = std::move(fallback);
                    } else {
                        log::warn(
                            "region {} has room for {} of {} required dungeons",
                            plan_.region,
                            index,
                            minimum
                        );
                    }
                }
                break;
            }
        }
        if (home) {
            place_(shrine);
        }
        if (density_(params.ruins_density)) {
            place_(ruins);
        }
        if (density_(params.graveyard_density)) {
            place_(graveyard);
        }
        return rejected_;
    }

private:
    auto random_(
        int32 count
    ) -> int32 {
        return static_cast<int32>(dice_() % static_cast<uint32>(count));
    }

    auto density_(
        float32 density
    ) -> bool {
        return static_cast<float32>(random_(10000)) < density * 10000.0F;
    }

    auto seed_() -> uint64 {
        const uint64 upper = static_cast<uint64>(dice_()) << 32U;
        return upper | dice_();
    }

    auto nearby_(
        int32 trial
    ) -> vec2i {
        if (trial == 0) {
            return site_;
        }
        if (trial == 1) {
            return origin_;
        }
        const auto offset = [&]() { return random_(reach_ * 2 + 1) - reach_; };
        return (trial % 2 == 0 ? origin_ : site_) + vec2i{offset(), offset()};
    }

    auto place_(
        const placement_rules& rules
    ) -> void {
        const auto seed = seed_();
        for (int32 trial = 0; trial < rules.attempts; ++trial) {
            if (surface_at(relief_, plan_, nearby_(trial), rules, seed)) {
                return;
            }
            ++rejected_;
        }
    }

    auto spec_(
        int32 index
    ) -> dungeon_spec {
        const auto& params    = relief_.params();
        const int32 rank      = std::abs(cell_.x) + std::abs(cell_.y) + index;
        const int32 automatic = rank == 0 ? 2 : rank == 1 ? 4 : 5 + random_(2);
        return {
            .floors =
                params.dungeon_floors == 0 ? automatic : std::clamp(params.dungeon_floors, 2, 6),
            .rooms     = params.dungeon_rooms == 0 ? 0 : std::clamp(params.dungeon_rooms, 8, 16),
            .branching = static_cast<int32>(
                std::lround(std::clamp(params.dungeon_branching, 0.0F, 1.0F) * 100.0F)
            )
        };
    }

    auto reserve_(
        region_plan& fallback, int32 count, bool home, bool terminal
    ) -> bool {
        if (home || terminal) {
            auto landmark      = home ? altar : finale;
            landmark.variation = 0;
            if (!surface_at(relief_, fallback, origin_, landmark, seed_())) {
                return false;
            }
        }
        constexpr int32 edge = region_map::core_half_voxels;
        constexpr int32 x    = edge - 32;
        constexpr int32 z    = edge - 46;
        const std::array sites{vec2i{x, z}, vec2i{-x, z}, vec2i{x, z - edge}};
        for (int32 index = 0; index < count; ++index) {
            const auto spec = spec_(index);
            if (!reserve_dungeon(relief_, fallback, origin_ + sites[index], spec, seed_())) {
                return false;
            }
        }
        return true;
    }

    auto dungeon_(
        int32 index
    ) -> bool {
        const auto seed = seed_();
        auto spec       = spec_(index);
        for (const bool compact : {false, true}) {
            spec.compact = compact;
            for (int32 trial = 0; trial < 48; ++trial) {
                auto centre = nearby_(trial);
                if (index == 0 && region_map::is_home(cell_) && trial < 16) {
                    const int32 x = (trial % 2 == 0 ? 1 : -1) * (72 + random_(48));
                    centre        = {x, random_(129) - 64 - spec.entrance_offset(seed).y};
                }
                if (dungeon_at(relief_, plan_, centre, spec, seed)) {
                    return true;
                }
                ++rejected_;
            }
        }
        return false;
    }

    const relief_noise& relief_;
    region_plan& plan_;
    vec2i cell_;
    std::minstd_rand dice_;
    vec2i site_{};
    vec2i origin_{};
    int32 reach_     = 0;
    uint32 rejected_ = 0;
};

}  // namespace

structure_planner::structure_planner(
    const relief_noise& relief
)
    : relief_{&relief} {}

auto structure_planner::plan(
    region_plan& plan
) const -> uint32 {
    const auto region = relief_->get_regions().registry().describe(plan.region);
    if (region.kind == region_kind::empty) {
        return 0;
    }
    return site_search{*relief_, plan, region.cell}.run();
}

}  // namespace vw::game
