module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {
namespace {

constexpr int32 straight_cost = 10;
constexpr int32 diagonal_cost = 14;
constexpr int32 level_cost    = 4;

auto key_of(
    const vec3i& cell
) -> uint64 {
    constexpr uint64 mask = (uint64{1} << 21) - 1;
    constexpr int32 bias  = 1 << 20;
    return (static_cast<uint64>(cell.x + bias) & mask) |
        ((static_cast<uint64>(cell.y + bias) & mask) << 21) |
        ((static_cast<uint64>(cell.z + bias) & mask) << 42);
}

struct ground_reader final {
    const ecs::world_grid* grid;
    std::span<const vec3f> crowd;
    cell_table<bool>* memo               = nullptr;
    mutable const ecs::chunk* near_chunk = nullptr;
    mutable vec3i near_coord{0, 0, 0};
    mutable bool near_known = false;
    mutable bool near_stone = false;
    walker_shape walker;
    float32 unit;
    int32 climb;
    int32 drop;
    int32 leap;

    ground_reader(
        const ecs::world_grid& g,
        const walker_shape& w,
        std::span<const vec3f> standing,
        cell_table<bool>* remembered = nullptr
    )
        : grid{&g}
        , crowd{standing}
        , memo{remembered}
        , walker{w}
        , unit{static_cast<float32>(g.world_units_per_voxel())}
        , climb{std::max(static_cast<int32>(std::floor(w.leg_voxels)), 1)}
        , drop{std::max({static_cast<int32>(std::floor(w.height / unit)), climb, w.drop_voxels})}
        , leap{std::max(w.jump_voxels, climb)} {}

    [[nodiscard]] auto solid(
        int32 x, int32 y, int32 z
    ) const -> bool {
        constexpr int32 side = ecs::chunk::size;
        const auto part = [](int32 at) { return at >= 0 ? at / side : (at - side + 1) / side; };
        const vec3i coord{part(x), part(y), part(z)};
        if (!near_known || coord != near_coord) {
            near_chunk = grid->find_chunk(coord);
            near_stone = near_chunk == nullptr &&
                grid->chunk_kind(coord) == ecs::world_chunk_kind::stone;
            near_coord = coord;
            near_known = true;
        }
        const vec3i local{x - (coord.x * side), y - (coord.y * side), z - (coord.z * side)};
        return near_stone || (near_chunk != nullptr && !near_chunk->get_color(local).is_empty()) ||
            grid->fixture_at({x, y, z}).is_valid();
    }

    [[nodiscard]] auto crowded(
        const vec3i& cell
    ) const -> bool {
        const vec3f at = centre(cell);
        for (const vec3f& body : crowd) {
            if (std::abs(body.x - at.x) < unit * 0.75f && std::abs(body.z - at.z) < unit * 0.75f &&
                std::abs(body.y - at.y) < walker.height) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] auto centre(
        const vec3i& cell
    ) const -> vec3f {
        return {
            (static_cast<float32>(cell.x) + 0.5f) * unit,
            static_cast<float32>(cell.y) * unit,
            (static_cast<float32>(cell.z) + 0.5f) * unit,
        };
    }

    [[nodiscard]] auto stands(
        const vec3i& cell
    ) const -> bool {
        if (memo == nullptr) {
            return measured_stands(cell);
        }
        const uint64 key = key_of(cell);
        if (const bool* known = memo->find(key)) {
            return *known;
        }
        const bool fits = measured_stands(cell);
        memo->put(key, fits);
        return fits;
    }

    [[nodiscard]] auto measured_stands(
        const vec3i& cell
    ) const -> bool {
        if (!solid(cell.x, cell.y - 1, cell.z) || solid(cell.x, cell.y, cell.z)) {
            return false;
        }
        const vec3f at      = centre(cell);
        const float32 leg   = std::min(walker.leg_voxels * unit, walker.height * 0.75f);
        const auto is_solid = [this](int32 x, int32 y, int32 z) { return solid(x, y, z); };
        return physics::body_fits(
            is_solid,
            unit,
            physics::footprint{
                .x = at.x, .z = at.z, .half_x = walker.half_width, .half_z = walker.half_width
            },
            at.y + leg,
            at.y + walker.height
        );
    }

    [[nodiscard]] auto floor_near(
        const vec3f& point, int32 search
    ) const -> std::optional<vec3i> {
        const vec3i base{
            static_cast<int32>(std::floor(point.x / unit)),
            static_cast<int32>(std::floor((point.y + (unit * 0.25f)) / unit)),
            static_cast<int32>(std::floor(point.z / unit)),
        };
        std::optional<vec3i> best;
        float32 nearest = std::numeric_limits<float32>::max();
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                for (int32 y = base.y + climb; y >= base.y - search; --y) {
                    const vec3i cell{base.x + dx, y, base.z + dz};
                    if (!stands(cell)) {
                        continue;
                    }
                    const vec3f at     = centre(cell);
                    const float32 away = std::abs(at.x - point.x) + std::abs(at.z - point.z) +
                        (std::abs(at.y - point.y) * 0.5f);
                    if (away < nearest) {
                        nearest = away;
                        best    = cell;
                    }
                    break;
                }
            }
            if (best && nearest < unit * 0.75f) {
                break;
            }
        }
        return best;
    }

    [[nodiscard]] auto jump(
        const vec3i& from, int32 dx, int32 dz
    ) const -> std::optional<vec3i> {
        for (int32 y = from.y + leap; y > from.y + climb; --y) {
            const vec3i cell{from.x + dx, y, from.z + dz};
            if (!stands(cell)) {
                continue;
            }
            const vec3f at      = centre(from);
            const auto is_solid = [this](int32 sx, int32 sy, int32 sz) {
                return solid(sx, sy, sz);
            };
            const float32 lift = static_cast<float32>(cell.y - from.y) * unit;
            if (physics::body_fits(
                    is_solid,
                    unit,
                    physics::footprint{
                        .x      = at.x,
                        .z      = at.z,
                        .half_x = walker.half_width,
                        .half_z = walker.half_width
                    },
                    at.y + walker.height,
                    at.y + walker.height + lift
                )) {
                return cell;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] auto step(
        const vec3i& from, int32 dx, int32 dz
    ) const -> std::optional<vec3i> {
        const auto beside = [&](int32 sx, int32 sz) -> std::optional<vec3i> {
            for (int32 y = from.y + climb; y >= from.y - drop; --y) {
                const vec3i cell{from.x + sx, y, from.z + sz};
                if (stands(cell)) {
                    return cell;
                }
            }
            return std::nullopt;
        };

        const auto there = beside(dx, dz);
        if (!there) {
            return std::nullopt;
        }
        if (there->y > from.y) {
            const vec3f at      = centre(from);
            const auto is_solid = [this](int32 x, int32 y, int32 z) { return solid(x, y, z); };
            const float32 lift  = static_cast<float32>(there->y - from.y) * unit;
            if (!physics::body_fits(
                    is_solid,
                    unit,
                    physics::footprint{
                        .x      = at.x,
                        .z      = at.z,
                        .half_x = walker.half_width,
                        .half_z = walker.half_width
                    },
                    at.y + walker.height,
                    at.y + walker.height + lift
                )) {
                return std::nullopt;
            }
        }
        if (there->y < from.y) {
            const vec3f at      = centre(*there);
            const auto is_solid = [this](int32 x, int32 y, int32 z) { return solid(x, y, z); };
            if (!physics::body_fits(
                    is_solid,
                    unit,
                    physics::footprint{
                        .x      = at.x,
                        .z      = at.z,
                        .half_x = walker.half_width,
                        .half_z = walker.half_width
                    },
                    at.y + walker.height,
                    (static_cast<float32>(from.y) * unit) + walker.height
                )) {
                return std::nullopt;
            }
        }
        if (dx != 0 && dz != 0) {
            const auto one = beside(dx, 0);
            const auto two = beside(0, dz);
            if (!one || !two || one->y != from.y || two->y != from.y || there->y != from.y) {
                return std::nullopt;
            }
        }
        return there;
    }
};

auto cell_of(
    uint64 key
) -> vec3i {
    constexpr uint64 mask = (uint64{1} << 21) - 1;
    constexpr int32 bias  = 1 << 20;
    return {
        static_cast<int32>(key & mask) - bias,
        static_cast<int32>((key >> 21) & mask) - bias,
        static_cast<int32>((key >> 42) & mask) - bias,
    };
}

auto gap(
    const vec3i& from, const vec3i& to
) -> int32 {
    const int32 dx = std::abs(to.x - from.x);
    const int32 dz = std::abs(to.z - from.z);
    return (straight_cost * std::max(dx, dz)) +
        ((diagonal_cost - straight_cost) * std::min(dx, dz)) +
        (level_cost * std::abs(to.y - from.y));
}

}  // namespace

auto path_search::stand_near(
    const ecs::world_grid& grid, const walker_shape& walker, const vec3f& point
) const -> std::optional<vec3f> {
    const ground_reader ground{grid, walker, {}, memo_for_(grid, walker)};
    if (const auto cell = ground.floor_near(point, limits_.floor_search_cells)) {
        return ground.centre(*cell);
    }
    return std::nullopt;
}

auto path_search::memo_for_(
    const ecs::world_grid& grid, const walker_shape& walker
) const -> cell_table<bool>* {
    constexpr std::size_t most_remembered = std::size_t{1} << 17;

    const uint64 serial = grid.occupancy_serial();
    if (serial != memo_serial_ || walker != memo_walker_ || stand_memo_.size() > most_remembered) {
        stand_memo_.clear();
        memo_serial_ = serial;
        memo_walker_ = walker;
    }
    return &stand_memo_;
}

auto path_search::set_crowd(
    std::span<const vec3f> standing
) -> void {
    crowd_.assign(standing.begin(), standing.end());
}

auto path_search::walks_straight(
    const ecs::world_grid& grid, const walker_shape& walker, const vec3f& from, const vec3f& to
) const -> bool {
    const ground_reader ground{grid, walker, crowd_, memo_for_(grid, walker)};
    const auto start = ground.floor_near(from, limits_.floor_search_cells);
    const auto goal  = ground.floor_near(to, limits_.floor_search_cells);
    if (!start || !goal) {
        return false;
    }
    if (std::max(std::abs(goal->x - start->x), std::abs(goal->z - start->z)) >
        limits_.straight_cells) {
        return false;
    }

    const vec3f a      = ground.centre(*start);
    const vec3f b      = ground.centre(*goal);
    const float32 run  = std::sqrt(((b.x - a.x) * (b.x - a.x)) + ((b.z - a.z) * (b.z - a.z)));
    const float32 pace = ground.unit * 0.25f;
    vec3i at           = *start;
    for (float32 gone = pace; gone < run + pace; gone += pace) {
        const float32 share = std::min(gone / std::max(run, math::epsilon), 1.0f);
        const int32 x = static_cast<int32>(std::floor((a.x + ((b.x - a.x) * share)) / ground.unit));
        const int32 z = static_cast<int32>(std::floor((a.z + ((b.z - a.z) * share)) / ground.unit));
        if (x == at.x && z == at.z) {
            continue;
        }
        if (std::abs(x - at.x) > 1 || std::abs(z - at.z) > 1) {
            return false;
        }
        const auto next = ground.step(at, x - at.x, z - at.z);
        if (!next || (*next != *goal && ground.crowded(*next))) {
            return false;
        }
        at = *next;
    }
    return at == *goal;
}

auto path_search::find(
    const ecs::world_grid& grid,
    const walker_shape& walker,
    const vec3f& from,
    const vec3f& to,
    std::vector<vec3f>& out
) -> path_outcome {
    out.clear();
    if (!begin(grid, walker, from, to)) {
        return path_outcome::none;
    }
    return advance(grid, limits_.max_nodes, out).value_or(path_outcome::none);
}

auto path_search::begin(
    const ecs::world_grid& grid, const walker_shape& walker, const vec3f& from, const vec3f& to
) -> bool {
    last_expanded_ = 0;
    visited_.clear();
    open_.clear();

    const ground_reader ground{grid, walker, crowd_, memo_for_(grid, walker)};
    const auto start = ground.floor_near(from, limits_.floor_search_cells);
    if (!start) {
        return false;
    }
    start_ = *start;
    goal_ =
        ground.floor_near(to, limits_.floor_search_cells)
            .value_or(
                vec3i{
                    static_cast<int32>(std::floor(to.x / ground.unit)),
                    static_cast<int32>(std::floor(to.y / ground.unit)),
                    static_cast<int32>(std::floor(to.z / ground.unit)),
                }
            );
    search_walker_ = walker;
    search_crowd_.assign(crowd_.begin(), crowd_.end());

    visited_.put(key_of(start_), {.parent = key_of(start_), .cost = 0});
    open_.push_back({.rank = gap(start_, goal_), .cost = 0, .cell = start_});

    nearest_      = start_;
    nearest_left_ = gap(start_, goal_);
    return true;
}

auto path_search::advance(
    const ecs::world_grid& grid, uint32 nodes, std::vector<vec3f>& out
) -> std::optional<path_outcome> {
    const ground_reader ground{
        grid, search_walker_, search_crowd_, memo_for_(grid, search_walker_)
    };

    const uint32 pause = last_expanded_ + nodes;
    bool reached       = false;

    while (!open_.empty() && last_expanded_ < limits_.max_nodes) {
        if (last_expanded_ >= pause) {
            return std::nullopt;
        }
        std::pop_heap(open_.begin(), open_.end());
        const open_cell now = open_.back();
        open_.pop_back();

        visited_cell* const seen = visited_.find(key_of(now.cell));
        if (seen == nullptr || seen->closed || now.cost > seen->cost) {
            continue;
        }
        seen->closed = true;
        ++last_expanded_;

        const int32 left = gap(now.cell, goal_);
        if (left < nearest_left_) {
            nearest_left_ = left;
            nearest_      = now.cell;
        }
        if (now.cell == goal_) {
            reached  = true;
            nearest_ = goal_;
            break;
        }

        const auto reach = [&](const std::optional<vec3i>& next, int32 move_cost) {
            if (!next || std::abs(next->x - start_.x) > limits_.reach_cells ||
                std::abs(next->z - start_.z) > limits_.reach_cells) {
                return;
            }
            const int32 cost = now.cost + move_cost +
                (level_cost * std::abs(next->y - now.cell.y)) +
                (ground.crowded(*next) ? limits_.crowd_cost : 0);
            const uint64 key = key_of(*next);
            if (const visited_cell* found = visited_.find(key);
                found != nullptr && (found->closed || found->cost <= cost)) {
                return;
            }
            visited_.put(key, {.parent = key_of(now.cell), .cost = cost});
            open_.push_back({.rank = cost + gap(*next, goal_), .cost = cost, .cell = *next});
            std::push_heap(open_.begin(), open_.end());
        };

        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) {
                    continue;
                }
                const bool diagonal = dx != 0 && dz != 0;
                reach(ground.step(now.cell, dx, dz), diagonal ? diagonal_cost : straight_cost);
                if (!diagonal && ground.leap > ground.climb) {
                    reach(ground.jump(now.cell, dx, dz), straight_cost + limits_.jump_cost);
                }
            }
        }
    }

    out.clear();
    open_.clear();
    if (nearest_ == start_) {
        return reached ? path_outcome::reached : path_outcome::none;
    }
    for (uint64 key = key_of(nearest_); key != key_of(start_);) {
        out.push_back(ground.centre(cell_of(key)));
        const visited_cell* const cell = visited_.find(key);
        if (cell == nullptr) {
            break;
        }
        key = cell->parent;
    }
    std::ranges::reverse(out);
    return reached ? path_outcome::reached : path_outcome::partial;
}

}  // namespace vw::game
