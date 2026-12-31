module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;

namespace vw::game {

namespace {

using ::vw::content::placed_object;
using ::vw::content::plan_box;

constexpr int32 grid_side       = 4;
constexpr int32 grid_area       = grid_side * grid_side;
constexpr int32 stair_margin    = 16;
constexpr int32 entrance_margin = 5;
constexpr int32 stair_width     = 5;
constexpr int32 format_version  = 1;

auto mirror(
    uint64 seed
) -> int32 {
    return (seed & 1U) != 0 ? 1 : -1;
}

auto corridor(
    dungeon_layout& layout, vec3i a, vec3i b
) -> void {
    if (a == b) {
        return;
    }
    const auto radius = stair_width / 2;
    const vec3i side  = a.x == b.x ? vec3i{radius, 0, 0} : vec3i{0, 0, radius};
    layout.passages.push_back(
        {.low = vec3i{std::min(a.x, b.x), a.y, std::min(a.z, b.z)} - side,
         .high =
             vec3i{
                 std::max(a.x, b.x), a.y + dungeon_layout::passage_height - 1, std::max(a.z, b.z)
             } +
             side}
    );
}

auto walk_to(
    dungeon_layout& layout, vec3i at
) -> void {
    if (layout.route.back() != at) {
        corridor(layout, layout.route.back(), at);
        layout.route.push_back(at);
    }
}

auto descend(
    dungeon_layout& layout, int32 floor, vec3i direction, int32 drop
) -> void {
    const vec3i top    = layout.route.back();
    const vec3i side   = vec3i{std::abs(direction.z), 0, std::abs(direction.x)} * (stair_width / 2);
    const vec3i step   = direction - vec3i{0, 1, 0};
    const vec3i bottom = top + (step * drop);
    layout.stairs.push_back(
        {.top           = top,
         .bottom        = bottom,
         .floor         = floor,
         .first_passage = layout.passages.size(),
         .step_count    = static_cast<std::size_t>(drop)}
    );
    for (int32 i = 1; i <= drop; ++i) {
        const vec3i at = top + step * i;
        layout.passages.push_back(
            {.low = at - side, .high = at + side + vec3i{0, dungeon_layout::passage_height - 1, 0}}
        );
    }
    layout.route.push_back(bottom);
}

auto entry_stairs(
    dungeon_layout& layout, const dungeon_spec& spec, int32 turn
) -> void {
    constexpr int32 drop = dungeon_layout::floor_drop;
    walk_to(layout, layout.entrance + vec3i{0, 0, 3});
    if (!spec.folded()) {
        descend(layout, 0, {0, 0, 1}, spec.descent);
        return;
    }
    descend(layout, 0, {0, 0, 1}, drop);
    walk_to(layout, layout.route.back() + vec3i{0, 0, 9});
    const std::array directions{
        vec3i{turn, 0, 0}, vec3i{0, 0, -1}, vec3i{-turn, 0, 0}, vec3i{0, 0, 1}
    };
    for (int32 depth = drop; depth < spec.descent; depth += dungeon_spec::lap_drop) {
        for (const auto direction : directions) {
            walk_to(layout, layout.route.back() + direction * 3);
            descend(layout, 0, direction, drop);
            walk_to(layout, layout.route.back() + direction * 3);
        }
    }
}

auto room_count(
    const dungeon_spec& spec, std::minstd_rand& dice
) -> int32 {
    if (spec.rooms != 0) {
        return spec.rooms;
    }
    if (spec.floors == 2) {
        return 8 + static_cast<int32>(dice() % 3U);
    }
    if (spec.floors <= 4) {
        return 10 + static_cast<int32>(dice() % 4U);
    }
    return 12 + static_cast<int32>(dice() % 5U);
}

struct edge {
    int32 a;
    int32 b;
};

class floor_plan {
public:
    floor_plan(
        dungeon_layout& layout,
        const dungeon_spec& spec,
        vec3i centre,
        int32 floor,
        int32 turn,
        std::minstd_rand& dice
    )
        : layout_{layout}, spec_{spec}, centre_{centre}, floor_{floor}, turn_{turn}, dice_{dice} {}

    auto build() -> void {
        const int32 count     = room_count(spec_, dice_);
        const int32 loop      = static_cast<int32>(dice_() % 3U);
        const int32 cross     = loop + static_cast<int32>(dice_() % 2U);
        constexpr int32 start = 1;
        constexpr int32 exit  = grid_area - 2;
        const int32 hall      = cross <= 1 ? 2 * grid_side + 2 : grid_side + 1;
        const bool last       = floor_ + 1 == spec_.floors;
        for (int32 i = 0; i < grid_side; ++i) {
            for (int32 x = 1; x <= 2; ++x) {
                if ((i < cross && x == 2) || (i > cross && x == 1)) {
                    continue;
                }
                const int32 at = x + (i * grid_side);
                room_(
                    at,
                    at == start            ? room_kind::landing :
                        at == exit && last ? room_kind::heart :
                        at == hall         ? room_kind::hall :
                                             room_kind::junction
                );
                walk_to(layout_, point_(at));
            }
        }
        const int32 corner = (loop == cross ? 1 + (loop + 1) * grid_side : 2 + loop * grid_side);
        room_(corner, room_kind::junction);
        link_(corner, 1 + loop * grid_side);
        link_(corner, 2 + (loop + 1) * grid_side);

        const int32 treasure = (dice_() & 1U) == 0 ? 0 : grid_area - 1;
        room_(treasure, room_kind::treasury);
        link_(treasure, treasure == 0 ? start : exit);
        const auto edges = [&](auto visit) {
            for (int32 a = 0; a < grid_area; ++a) {
                for (const int32 b : {a + 1, a + grid_side}) {
                    if (b >= grid_area || (b == a + 1 && b % grid_side == 0) || a == treasure ||
                        b == treasure) {
                        continue;
                    }
                    visit(a, b);
                }
            }
        };
        for (int32 built = 7; built < count; ++built) {
            std::array<edge, 2 * grid_area> frontier{};
            std::size_t size = 0;
            edges([&](int32 a, int32 b) {
                if (used_[a] != used_[b]) {
                    frontier[size++] = used_[a] ? edge{a, b} : edge{b, a};
                }
            });
            const auto [a, b] = frontier[dice_() % size];
            room_(b, (dice_() % 4U) == 0 ? room_kind::hall : room_kind::junction);
            link_(a, b);
        }
        edges([&](int32 a, int32 b) {
            if (used_[a] && used_[b] && !linked_[a][b] &&
                static_cast<int32>(dice_() % 100U) < spec_.branching) {
                link_(a, b);
            }
        });
        if (!last) {
            const int32 reach = turn_ * 9;
            const int32 lip   = point_(exit).z + direction_() * 12;
            const vec3i end   = point_(exit);
            walk_to(layout_, {centre_.x + reach, end.y, end.z});
            walk_to(layout_, {centre_.x + reach, end.y, lip});
            walk_to(layout_, {centre_.x + turn_ * 6, end.y, lip});
            descend(layout_, floor_ + 1, {-turn_, 0, 0}, dungeon_layout::floor_drop);
            const int32 y = end.y - dungeon_layout::floor_drop;
            walk_to(layout_, {centre_.x - reach, y, lip});
            walk_to(layout_, {centre_.x - reach, y, end.z});
        }
    }

private:
    auto direction_() const -> int32 {
        return floor_ % 2 == 0 ? 1 : -1;
    }

    auto point_(
        int32 index
    ) const -> vec3i {
        const int32 x = (2 * (index % grid_side) - 3) * turn_ * spec_.half_pitch();
        const int32 z = (2 * (index / grid_side) - 3) * direction_() * spec_.half_pitch();
        return centre_ + vec3i{x, 0, z};
    }

    auto link_(
        int32 a, int32 b
    ) -> void {
        linked_[a][b] = linked_[b][a] = true;
        corridor(layout_, point_(a), point_(b));
    }

    auto room_(
        int32 at, room_kind kind
    ) -> void {
        const vec3i feet   = point_(at);
        const bool large   = kind == room_kind::hall || kind == room_kind::heart;
        const int32 radius = large ?
            (spec_.compact ? 5 : 7) :
            (spec_.compact ? 3 : 4) + static_cast<int32>(dice_() % 2U);
        const int32 height =
            large ? dungeon_layout::hall_height : 5 + static_cast<int32>(dice_() % 2U);
        layout_.rooms.push_back(
            {.bounds =
                 {.low  = feet - vec3i{radius, 0, radius},
                  .high = feet + vec3i{radius, height - 1, radius}},
             .floor = floor_,
             .kind  = kind}
        );
        if (kind == room_kind::heart) {
            layout_.heart = feet;
        }
        used_[at] = true;
        if (previous_ >= 0 && !route_done_) {
            linked_[previous_][at] = linked_[at][previous_] = true;
        }
        previous_   = at;
        route_done_ = route_done_ || at == grid_area - 2;
    }

    dungeon_layout& layout_;
    const dungeon_spec& spec_;
    vec3i centre_;
    int32 floor_;
    int32 turn_;
    std::minstd_rand& dice_;
    std::array<bool, grid_area> used_{};
    std::array<std::array<bool, grid_area>, grid_area> linked_{};
    int32 previous_  = -1;
    bool route_done_ = false;
};

auto spec_of(
    const placed_object& object
) -> std::optional<dungeon_spec> {
    const auto& data = object.numbers;
    if (data.empty()) {
        return dungeon_spec{};
    }
    if (data.size() != 6 || data[0] != format_version || data[1] < 2 || data[1] > 6 ||
        (data[2] != 0 && (data[2] < 8 || data[2] > 16)) || data[4] < 0 || data[4] > 100 ||
        (data[5] != 0 && data[5] != 1)) {
        return std::nullopt;
    }
    const dungeon_spec spec{
        .floors    = data[1],
        .rooms     = data[2],
        .descent   = data[3],
        .branching = data[4],
        .compact   = data[5] != 0
    };
    if (spec.descent < dungeon_layout::floor_drop || spec.descent > dungeon_spec::deepest_entry ||
        (spec.folded() &&
         (!spec.compact ||
          (spec.descent - dungeon_layout::floor_drop) % dungeon_spec::lap_drop != 0))) {
        return std::nullopt;
    }
    return spec;
}

}  // namespace

auto dungeon_spec::half_size() const -> vec2i {
    return {
        3 * half_pitch() + (compact ? 6 : 8), 3 * half_pitch() + max_descent() / 2 + stair_margin
    };
}

auto dungeon_spec::entrance_offset(
    uint64 seed
) const -> vec2i {
    return {-mirror(seed) * half_pitch(), -half_size().y + entrance_margin};
}

auto dungeon_bounds(
    vec3i centre, dungeon_spec spec
) -> plan_box {
    const auto half   = spec.half_size();
    const int32 depth = spec.descent + (spec.floors - 1) * dungeon_layout::floor_drop;
    return {
        .low  = centre - vec3i{half.x, depth + 1, half.y},
        .high = centre + vec3i{half.x, dungeon_layout::facade_height, half.y}
    };
}

auto pack_dungeon(
    vec3i centre, uint64 seed, dungeon_spec spec
) -> placed_object {
    return {
        .kind    = std::string{dungeon_object},
        .seed    = seed,
        .bounds  = dungeon_bounds(centre, spec),
        .numbers = {
            format_version,
            spec.floors,
            spec.rooms,
            spec.descent,
            spec.branching,
            spec.compact ? 1 : 0
        }
    };
}

auto unpack_dungeon(
    const placed_object& object
) -> std::optional<dungeon_layout> {
    constexpr int32 first_voxel = ::vw::content::world_tile_min * ::vw::content::tile_side_voxels;
    constexpr int32 last_voxel =
        ((::vw::content::world_tile_max + 1) * ::vw::content::tile_side_voxels) - 1;
    constexpr int32 min_y = ::vw::content::world_chunk_min_y * ::vw::content::stored_chunk_side;
    constexpr int32 max_y =
        ((::vw::content::world_chunk_max_y + 1) * ::vw::content::stored_chunk_side) - 1;
    const auto low  = object.bounds.low;
    const auto high = object.bounds.high;
    if (object.kind != dungeon_object || low.x < first_voxel || low.z < first_voxel ||
        low.y < min_y || high.x > last_voxel || high.z > last_voxel || high.y > max_y ||
        low.x > high.x || low.z > high.z || low.y > high.y) {
        return std::nullopt;
    }
    const auto spec = spec_of(object);
    if (!spec) {
        return std::nullopt;
    }
    const vec3i centre{
        std::midpoint(low.x, high.x),
        high.y - dungeon_layout::facade_height,
        std::midpoint(low.z, high.z)
    };
    if (dungeon_bounds(centre, *spec) != object.bounds) {
        return std::nullopt;
    }
    dungeon_layout layout;
    layout.floors  = spec->floors;
    layout.compact = spec->compact;
    layout.rooms.reserve(static_cast<std::size_t>(spec->floors) * grid_area);
    layout.passages.reserve(static_cast<std::size_t>(spec->floors) * 44 + spec->descent);
    layout.stairs.reserve(static_cast<std::size_t>(spec->floors));
    const auto off  = spec->entrance_offset(object.seed);
    layout.entrance = centre + vec3i{off.x, 0, off.y};
    layout.route.push_back(layout.entrance);
    entry_stairs(layout, *spec, mirror(object.seed));
    std::minstd_rand dice{static_cast<uint32>(object.seed ^ (object.seed >> 32U))};
    for (int32 i = 0; i < spec->floors; ++i) {
        const auto at = centre +
            vec3i{0, -spec->descent - (i * dungeon_layout::floor_drop), spec->max_descent() / 2};
        floor_plan{layout, *spec, at, i, mirror(object.seed), dice}.build();
    }
    return layout;
}

}  // namespace vw::game
