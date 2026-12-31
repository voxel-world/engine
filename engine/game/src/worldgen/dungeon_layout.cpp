module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;

namespace vw::game {

namespace {

using ::vw::content::plan_box;

constexpr int32 lane       = 13;
constexpr int32 first      = -10;
constexpr int32 middle     = 7;
constexpr int32 last       = 24;
constexpr int32 entrance_z = -32;
constexpr vec3i below{
    dungeon_layout::half_width, (2 * dungeon_layout::floor_drop) + 1, dungeon_layout::half_length
};

auto tunnel(
    vec3i a, vec3i b
) -> plan_box {
    return {
        .low  = {std::min(a.x, b.x), a.y, std::min(a.z, b.z)},
        .high = {std::max(a.x, b.x), a.y + 4, std::max(a.z, b.z)}
    };
}

auto stairs(
    dungeon_layout& layout, vec3i from, vec3i direction
) -> void {
    const vec3i side{2 * direction.z, 0, 2 * direction.x};
    for (int32 step = 1; step <= dungeon_layout::floor_drop; ++step) {
        const vec3i at = from + (direction * step) - vec3i{0, step, 0};
        layout.passages.push_back(tunnel(at - side, at + side));
    }
}

auto build_floor(
    dungeon_layout& layout, vec3i centre, int32 floor, uint32 bits
) -> void {
    const auto room = [&](vec3i at, room_kind kind, int32 radius) {
        const int32 rise = kind == room_kind::hall || kind == room_kind::heart ? 6 : 5;
        layout.rooms.push_back(
            {.bounds =
                 {.low = at - vec3i{radius, 0, radius}, .high = at + vec3i{radius, rise, radius}},
             .floor = floor,
             .kind  = kind}
        );
    };
    const vec3i start    = centre + vec3i{0, 0, floor == 0 ? first : last};
    const vec3i end      = centre + vec3i{0, 0, floor == 0 ? last : first};
    const vec3i junction = centre + vec3i{0, 0, middle};
    room(start, room_kind::landing, 5);
    room(junction, room_kind::junction, 4 + static_cast<int32>(bits & 1U));
    room(end, floor == 0 ? room_kind::hall : room_kind::heart, 6);
    layout.passages.push_back(tunnel(start - vec3i{2, 0, 0}, end + vec3i{2, 0, 0}));
    if (floor == 1) {
        layout.heart = end;
    }

    const auto branch = [&](vec3i base, int32 sign, room_kind kind) {
        const vec3i annex = base + vec3i{sign * (17 + static_cast<int32>((bits >> 1U) & 3U)), 0, 0};
        room(annex, kind, 4);
        layout.passages.push_back(tunnel(base - vec3i{0, 0, 1}, annex + vec3i{0, 0, 1}));
    };
    const int32 side = (bits & 8U) != 0 ? 1 : -1;
    branch(junction, side, room_kind::treasury);
    if ((bits & 16U) != 0) {
        branch(junction, -side, room_kind::hall);
    }
    if ((bits & 32U) != 0) {
        branch(centre + vec3i{0, 0, first}, -side, room_kind::hall);
    }
}

}  // namespace

auto dungeon_bounds(
    vec3i centre
) -> plan_box {
    return {
        .low  = centre - below,
        .high = centre +
            vec3i{
                dungeon_layout::half_width,
                dungeon_layout::facade_height,
                dungeon_layout::half_length
            }
    };
}

auto unpack_dungeon(
    const ::vw::content::placed_object& object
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
        low.x > high.x || low.y > high.y || low.z > high.z ||
        dungeon_bounds(low + below) != object.bounds) {
        return std::nullopt;
    }
    const auto centre = low + below;
    dungeon_layout layout;
    layout.rooms.reserve(12);
    layout.passages.reserve(36);
    const int32 turn = (object.seed & 1U) != 0 ? 1 : -1;
    const int32 x    = -lane * turn;
    const int32 drop = dungeon_layout::floor_drop;
    layout.entrance  = centre + vec3i{x, 0, entrance_z};
    const vec3i lip  = layout.entrance + vec3i{0, 0, 3};
    layout.passages.push_back(tunnel(layout.entrance - vec3i{2, 0, 0}, lip + vec3i{2, 0, 0}));
    stairs(layout, lip, {0, 0, 1});
    layout.passages.push_back(
        tunnel(lip + vec3i{-2, -drop, drop}, centre + vec3i{x + 2, -drop, first})
    );
    build_floor(layout, centre + vec3i{x, -drop, 0}, 0, static_cast<uint32>(object.seed >> 1U));

    const vec3i landing = centre + vec3i{x, -drop, last};
    const vec3i top     = landing + vec3i{turn * 6, 0, 0};
    stairs(layout, top, {turn, 0, 0});
    layout.passages.push_back(
        tunnel(top + vec3i{turn * drop, -drop, -2}, centre + vec3i{-x, -2 * drop, last + 2})
    );
    build_floor(
        layout, centre + vec3i{-x, -2 * drop, 0}, 1, static_cast<uint32>(object.seed >> 9U)
    );
    return layout;
}

}  // namespace vw::game
