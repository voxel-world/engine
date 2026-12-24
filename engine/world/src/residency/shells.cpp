module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::tile_chunks;
using ::vw::content::tile_coord;
using ::vw::content::tile_of_column;

auto residency_planner::set_viewers(
    std::span<const residency_viewer> viewers
) -> bool {
    if (std::ranges::equal(viewers, viewers_)) {
        return false;
    }
    viewers_.assign(viewers.begin(), viewers.end());
    return true;
}

auto residency_planner::is_near(
    vec3i chunk
) const -> bool {
    return std::ranges::any_of(viewers_, [&](const residency_viewer& viewer) {
        return viewer.shells.near.contains(chunk - viewer.chunk);
    });
}

auto residency_planner::is_visible(
    vec3i chunk
) const -> bool {
    return std::ranges::any_of(viewers_, [&](const residency_viewer& viewer) {
        return viewer.shells.visible.contains(chunk - viewer.chunk);
    });
}

auto residency_planner::is_wanted(
    vec3i chunk
) const -> bool {
    return std::ranges::any_of(viewers_, [&](const residency_viewer& viewer) {
        return viewer.shells.visible.grown(residency_apron).contains(chunk - viewer.chunk);
    });
}

auto residency_planner::is_kept(
    vec3i chunk
) const -> bool {
    return std::ranges::any_of(viewers_, [&](const residency_viewer& viewer) {
        return viewer.shells.visible.grown(residency_apron + viewer.shells.unload_margin)
            .contains(chunk - viewer.chunk);
    });
}

auto residency_planner::levels_in_(
    range_of range, vec2i column
) const -> ::vw::content::level_set {
    ::vw::content::level_set levels;
    for (const auto& viewer : viewers_) {
        const shell_range shell = range(viewer);
        if (!shell.holds_column({column.x - viewer.chunk.x, column.y - viewer.chunk.z})) {
            continue;
        }
        const int32 reach = shell.half_height + shell.margin;
        for (int32 dy = -reach; dy <= reach; ++dy) {
            levels.set(viewer.chunk.y + dy);
        }
    }
    return levels;
}

auto residency_planner::visible_levels(
    vec2i column
) const -> ::vw::content::level_set {
    return levels_in_(visible_range_, column);
}

auto residency_planner::wanted_levels(
    vec2i column
) const -> ::vw::content::level_set {
    return levels_in_(wanted_range_, column);
}

auto residency_planner::distance_sq(
    vec2i column
) const -> int64 {
    int64 nearest = std::numeric_limits<int64>::max();
    for (const auto& viewer : viewers_) {
        const int64 x = column.x - viewer.chunk.x;
        const int64 z = column.y - viewer.chunk.z;
        nearest       = std::min(nearest, (x * x) + (z * z));
    }
    return nearest;
}

auto residency_planner::keeps_column(
    vec2i column
) const -> bool {
    return std::ranges::any_of(viewers_, [&](const residency_viewer& viewer) {
        return viewer.shells.visible.grown(residency_apron + viewer.shells.unload_margin)
            .holds_column({column.x - viewer.chunk.x, column.y - viewer.chunk.z});
    });
}

auto residency_planner::keeps_tile(
    tile_coord tile
) const -> bool {
    return std::ranges::any_of(viewers_, [&](const residency_viewer& viewer) {
        const tile_coord home = tile_of_column({viewer.chunk.x, viewer.chunk.z});
        return inside_round(
            {tile.x - home.x, tile.y - home.y},
            viewer.shells.far_tiles,
            viewer.shells.lookahead_tiles + 1
        );
    });
}

auto residency_planner::distance_sq(
    vec3i chunk
) const -> int64 {
    int64 nearest = std::numeric_limits<int64>::max();
    for (const auto& viewer : viewers_) {
        const vec3i away = chunk - viewer.chunk;
        nearest          = std::min(
            nearest, (int64{away.x} * away.x) + (int64{away.y} * away.y) + (int64{away.z} * away.z)
        );
    }
    return nearest;
}

auto residency_planner::tile_plan() const -> std::vector<planned_tile> {
    std::unordered_map<tile_coord, planned_tile> best;
    const auto offer = [&](tile_coord tile, tile_priority priority, int64 distance) {
        auto [found, inserted] = best.try_emplace(tile, planned_tile{tile, priority, distance});
        if (!inserted &&
            (priority < found->second.priority ||
             (priority == found->second.priority && distance < found->second.distance))) {
            found->second = {tile, priority, distance};
        }
    };
    for (const auto& viewer : viewers_) {
        const vec2i column{viewer.chunk.x, viewer.chunk.z};
        const tile_coord home = tile_of_column(column);
        const auto distance   = [&](tile_coord tile) -> int64 {
            const vec2i centre = (tile * tile_chunks) + vec2i{tile_chunks / 2, tile_chunks / 2};
            const vec2i away   = centre - column;
            return (int64{away.x} * away.x) + (int64{away.y} * away.y);
        };
        const auto cover = [&](const shell_range& shell, tile_priority priority) {
            const int32 reach     = shell.radius + shell.margin;
            const tile_coord low  = tile_of_column(column - vec2i{reach, reach});
            const tile_coord high = tile_of_column(column + vec2i{reach, reach});
            for (int32 tz = low.y; tz <= high.y; ++tz) {
                for (int32 tx = low.x; tx <= high.x; ++tx) {
                    const vec2i first = tile_coord{tx, tz} * tile_chunks;
                    const vec2i nearest{
                        std::clamp(column.x, first.x, first.x + tile_chunks - 1),
                        std::clamp(column.y, first.y, first.y + tile_chunks - 1)
                    };
                    if (shell.holds_column(nearest - column)) {
                        offer({tx, tz}, priority, distance({tx, tz}));
                    }
                }
            }
        };
        cover(viewer.shells.near, tile_priority::near);
        cover(viewer.shells.visible, tile_priority::visible);
        cover(
            viewer.shells.visible.grown(residency_apron + viewer.shells.unload_margin),
            tile_priority::edge
        );
        if (viewer.heading != vec2i{}) {
            for (int32 step = 1; step <= viewer.shells.lookahead_tiles; ++step) {
                const tile_coord ahead = home + (viewer.heading * step);
                for (int32 dz = -1; dz <= 1; ++dz) {
                    for (int32 dx = -1; dx <= 1; ++dx) {
                        offer(ahead + vec2i{dx, dz}, tile_priority::ahead, distance(ahead));
                    }
                }
            }
        }
        const int32 far = viewer.shells.far_tiles;
        for (int32 tz = home.y - far; tz <= home.y + far; ++tz) {
            for (int32 tx = home.x - far; tx <= home.x + far; ++tx) {
                if (inside_round({tx - home.x, tz - home.y}, far)) {
                    offer({tx, tz}, tile_priority::far, distance({tx, tz}));
                }
            }
        }
    }
    std::vector<planned_tile> plan;
    plan.reserve(best.size());
    for (const auto& [tile, entry] : best) {
        if (::vw::content::inside_world_tiles(tile)) {
            plan.push_back(entry);
        }
    }
    std::ranges::sort(plan, [](const planned_tile& a, const planned_tile& b) {
        if (a.priority != b.priority) {
            return a.priority < b.priority;
        }
        if (a.distance != b.distance) {
            return a.distance < b.distance;
        }
        return a.tile.x != b.tile.x ? a.tile.x < b.tile.x : a.tile.y < b.tile.y;
    });
    return plan;
}

}  // namespace vw::ecs
