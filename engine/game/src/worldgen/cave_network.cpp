module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

using ::vw::content::placed_object;
using ::vw::content::plan_box;

namespace {

constexpr int32 chunk_side    = ::vw::content::stored_chunk_side;
constexpr int32 packed_layout = 1;

struct spot_on_path {
    float32 distance = 0.0F;
    float32 floor    = 0.0F;
};

auto nearest_on_path(
    std::span<const vec3i> path, float32 x, float32 z
) -> spot_on_path {
    spot_on_path best{.distance = std::numeric_limits<float32>::max()};
    for (std::size_t at = 0; at + 1 < path.size(); ++at) {
        const auto ax          = static_cast<float32>(path[at].x);
        const auto az          = static_cast<float32>(path[at].z);
        const float32 dx       = static_cast<float32>(path[at + 1].x) - ax;
        const float32 dz       = static_cast<float32>(path[at + 1].z) - az;
        const float32 whole    = (dx * dx) + (dz * dz);
        const float32 share    = whole > 0.0F ?
               std::clamp((((x - ax) * dx) + ((z - az) * dz)) / whole, 0.0F, 1.0F) :
               0.0F;
        const float32 ox       = x - (ax + (dx * share));
        const float32 oz       = z - (az + (dz * share));
        const float32 distance = std::sqrt((ox * ox) + (oz * oz));
        if (distance < best.distance) {
            best = {
                .distance = distance,
                .floor    = std::lerp(
                    static_cast<float32>(path[at].y), static_cast<float32>(path[at + 1].y), share
                ),
            };
        }
    }
    return best;
}

auto swollen(
    int32 size, float32 swell
) -> int32 {
    return static_cast<int32>(std::ceil(static_cast<float32>(size) * (1.0F + swell)));
}

auto box_of(
    const cave_room& room
) -> plan_box {
    const int32 reach = swollen(room.radius, cave_network::room_swell);
    return {
        .low  = room.floor - vec3i{reach, cave_network::room_dip, reach},
        .high = room.floor + vec3i{reach, swollen(room.height, cave_network::room_swell), reach},
    };
}

auto box_of(
    const cave_passage& passage
) -> plan_box {
    const int32 reach = swollen(passage.radius, cave_network::passage_swell);
    const int32 rise  = swollen(passage.height, cave_network::passage_swell);
    plan_box box{.low = passage.path.front(), .high = passage.path.front()};
    for (const vec3i at : passage.path) {
        box.low = {std::min(box.low.x, at.x), std::min(box.low.y, at.y), std::min(box.low.z, at.z)};
        box.high = {
            std::max(box.high.x, at.x), std::max(box.high.y, at.y), std::max(box.high.z, at.z)
        };
    }
    box.low  = box.low - vec3i{reach, 0, reach};
    box.high = box.high + vec3i{reach, rise, reach};
    return box;
}

auto join(
    plan_box a, const plan_box& b
) -> plan_box {
    a.low  = {std::min(a.low.x, b.low.x), std::min(a.low.y, b.low.y), std::min(a.low.z, b.low.z)};
    a.high = {
        std::max(a.high.x, b.high.x), std::max(a.high.y, b.high.y), std::max(a.high.z, b.high.z)
    };
    return a;
}

class wall_noise {
public:
    static constexpr int32 step   = 4;
    static constexpr int32 cells  = chunk_side / step;
    static constexpr int32 points = cells + 1;

    wall_noise(
        const perlin_noise& noise, vec3i corner
    )
        : values_(static_cast<std::size_t>(points * points * points)) {
        constexpr float64 frequency = 0.085;
        for (int32 y = 0; y < points; ++y) {
            for (int32 z = 0; z < points; ++z) {
                for (int32 x = 0; x < points; ++x) {
                    const vec3i at           = corner + (vec3i{x, y, z} * step);
                    const auto raw           = static_cast<float32>(noise.noise3d(
                        (static_cast<float64>(at.x) * frequency) + 517.3,
                        (static_cast<float64>(at.y) * frequency) + 13.7,
                        (static_cast<float64>(at.z) * frequency) + 241.9
                    ));
                    values_[index_(x, y, z)] = std::clamp(0.45F + (raw * 0.9F), 0.0F, 1.0F);
                }
            }
        }
    }

    [[nodiscard]] auto at(
        vec3i local
    ) const -> float32 {
        const vec3i cell{local.x / step, local.y / step, local.z / step};
        const float32 tx   = static_cast<float32>(local.x % step) / static_cast<float32>(step);
        const float32 ty   = static_cast<float32>(local.y % step) / static_cast<float32>(step);
        const float32 tz   = static_cast<float32>(local.z % step) / static_cast<float32>(step);
        const auto along_x = [&](int32 dy, int32 dz) {
            return std::lerp(
                values_[index_(cell.x, cell.y + dy, cell.z + dz)],
                values_[index_(cell.x + 1, cell.y + dy, cell.z + dz)],
                tx
            );
        };
        return std::lerp(
            std::lerp(along_x(0, 0), along_x(1, 0), ty),
            std::lerp(along_x(0, 1), along_x(1, 1), ty),
            tz
        );
    }

private:
    [[nodiscard]] static auto index_(
        int32 x, int32 y, int32 z
    ) -> std::size_t {
        return static_cast<std::size_t>((((y * points) + z) * points) + x);
    }

    std::vector<float32> values_;
};

class cave_shape final : public ecs::object_shape {
public:
    cave_shape(
        cave_network network, uint64 seed
    )
        : network_{std::move(network)}, noise_{static_cast<uint32>(seed ^ (seed >> 32U))} {
        for (const auto& room : network_.rooms) {
            room_boxes_.push_back(box_of(room));
        }
        for (const auto& passage : network_.passages) {
            passage_boxes_.push_back(box_of(passage));
        }
    }

    [[nodiscard]] auto touches(
        vec3i chunk
    ) const -> bool override {
        const vec3i low   = chunk * chunk_side;
        const vec3i high  = low + vec3i{chunk_side - 1};
        const auto inside = [&](const plan_box& box) { return box.meets(low, high); };
        return std::ranges::any_of(room_boxes_, inside) ||
            std::ranges::any_of(passage_boxes_, inside);
    }

    auto fill(
        ecs::terrain_chunk_draft& chunk
    ) const -> void override {
        const vec3i corner = chunk.coord * chunk_side;
        const wall_noise walls{noise_, corner};
        for (std::size_t at = 0; at < network_.rooms.size(); ++at) {
            const auto& room  = network_.rooms[at];
            const auto radius = static_cast<float32>(room.radius);
            carve_(
                chunk,
                corner,
                walls,
                room_boxes_[at],
                cave_network::room_swell,
                [&](int32 x, int32 z) {
                    const auto dx        = static_cast<float32>(x - room.floor.x);
                    const auto dz        = static_cast<float32>(z - room.floor.z);
                    const float32 across = ((dx * dx) + (dz * dz)) / (radius * radius);
                    return hollow{
                        .floor  = room.floor.y - dip_(x, z, across),
                        .base   = room.floor.y,
                        .across = across,
                        .height = static_cast<float32>(room.height),
                    };
                }
            );
        }
        for (std::size_t at = 0; at < network_.passages.size(); ++at) {
            const auto& passage = network_.passages[at];
            const auto radius   = static_cast<float32>(passage.radius);
            carve_(
                chunk,
                corner,
                walls,
                passage_boxes_[at],
                cave_network::passage_swell,
                [&](int32 x, int32 z) {
                    const auto spot = nearest_on_path(
                        passage.path, static_cast<float32>(x), static_cast<float32>(z)
                    );
                    const float32 across = spot.distance / radius;
                    const auto floor     = static_cast<int32>(std::lround(spot.floor));
                    return hollow{
                        .floor  = floor,
                        .base   = floor,
                        .across = across * across,
                        .height = static_cast<float32>(passage.height),
                    };
                }
            );
        }
    }

private:
    struct hollow {
        int32 floor    = 0;
        int32 base     = 0;
        float32 across = 0.0F;
        float32 height = 1.0F;
    };

    [[nodiscard]] auto dip_(
        int32 x, int32 z, float32 across
    ) const -> int32 {
        if (across >= 1.0F) {
            return 0;
        }
        constexpr float64 frequency = 0.05;
        const auto raw              = static_cast<float32>(noise_.noise2d(
            (static_cast<float64>(x) * frequency) + 71.5,
            (static_cast<float64>(z) * frequency) - 39.1
        ));
        const float32 depth         = std::clamp(0.5F + raw, 0.0F, 1.0F) * (1.0F - across) *
            static_cast<float32>(cave_network::room_dip);
        return static_cast<int32>(std::lround(depth));
    }

    template <typename Hollow>
    auto carve_(
        ecs::terrain_chunk_draft& chunk,
        vec3i corner,
        const wall_noise& walls,
        const plan_box& box,
        float32 swell,
        Hollow&& hollow_at
    ) const -> void {
        const vec3i last = corner + vec3i{chunk_side - 1};
        if (!box.meets(corner, last)) {
            return;
        }
        const float32 widest = (1.0F + swell) * (1.0F + swell);
        for (int32 z = std::max(box.low.z, corner.z); z <= std::min(box.high.z, last.z); ++z) {
            for (int32 x = std::max(box.low.x, corner.x); x <= std::min(box.high.x, last.x); ++x) {
                const hollow at = hollow_at(x, z);
                if (at.across >= widest) {
                    continue;
                }
                const auto rise   = at.height * std::sqrt(widest - at.across);
                const int32 above = at.base + static_cast<int32>(std::ceil(rise));
                for (int32 y = std::max(at.floor, corner.y); y <= std::min(above, last.y); ++y) {
                    const auto up     = static_cast<float32>(std::max(0, y - at.base)) / at.height;
                    const float32 far = at.across + (up * up);
                    const vec3i local = vec3i{x, y, z} - corner;
                    const float32 bound = 1.0F + (swell * walls.at(local));
                    if (far < bound * bound) {
                        static_cast<void>(chunk.voxels.set_voxel(local, voxel{}));
                    }
                }
            }
        }
    }

    cave_network network_;
    perlin_noise noise_;
    std::vector<plan_box> room_boxes_;
    std::vector<plan_box> passage_boxes_;
};

class dice {
public:
    explicit dice(
        uint64 seed
    )
        : state_{seed} {}

    [[nodiscard]] auto bits() -> uint64 {
        state_ += 0x9E3779B97F4A7C15ULL;
        uint64 h = state_;
        h        = (h ^ (h >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        h        = (h ^ (h >> 27U)) * 0x94D049BB133111EBULL;
        return h ^ (h >> 31U);
    }

    [[nodiscard]] auto unit() -> float32 {
        return static_cast<float32>(bits() >> 40U) / static_cast<float32>(1U << 24U);
    }

    [[nodiscard]] auto between(
        float32 low, float32 high
    ) -> float32 {
        return low + ((high - low) * unit());
    }

    [[nodiscard]] auto whole(
        int32 low, int32 high
    ) -> int32 {
        return low + static_cast<int32>(bits() % static_cast<uint64>(high - low + 1));
    }

private:
    uint64 state_;
};

class ground_grid {
public:
    static constexpr int32 step   = 16;
    static constexpr int32 cells  = ((2 * cave_planner::network_half) / step) + 2;
    static constexpr int32 points = cells + 1;

    ground_grid(
        const relief_noise& relief, vec2i centre, ::vw::content::region_id region
    )
        : corner_{centre - vec2i{cave_planner::network_half, cave_planner::network_half}}
        , nodes_(static_cast<std::size_t>(points * points)) {
        for (int32 z = 0; z < points; ++z) {
            for (int32 x = 0; x < points; ++x) {
                const vec2i at   = corner_ + (vec2i{x, z} * step);
                const auto shape = relief.shape_at(at.x, at.y);
                const bool owned = !shape.is_void() &&
                    relief.get_regions().region_at(
                        static_cast<float64>(at.x), static_cast<float64>(at.y)
                    ) == region;
                nodes_[static_cast<std::size_t>((z * points) + x)] = {
                    .surface = shape.surface, .bottom = shape.bottom, .owned = owned
                };
                any_ = any_ || owned;
            }
        }
    }

    struct layer {
        int32 roof   = std::numeric_limits<int32>::lowest();
        int32 bottom = std::numeric_limits<int32>::max();
    };

    [[nodiscard]] auto at(
        int32 x, int32 z
    ) const -> std::optional<layer> {
        const int32 cx = ::vw::content::tile_floor_div(x - corner_.x, step);
        const int32 cz = ::vw::content::tile_floor_div(z - corner_.y, step);
        if (cx < 0 || cz < 0 || cx >= cells || cz >= cells) {
            return std::nullopt;
        }
        layer found{
            .roof   = std::numeric_limits<int32>::max(),
            .bottom = std::numeric_limits<int32>::lowest(),
        };
        for (const vec2i corner : {vec2i{0, 0}, vec2i{1, 0}, vec2i{0, 1}, vec2i{1, 1}}) {
            const node& held =
                nodes_[static_cast<std::size_t>(((cz + corner.y) * points) + cx + corner.x)];
            if (!held.owned) {
                return std::nullopt;
            }
            found.roof   = std::min(found.roof, held.surface);
            found.bottom = std::max(found.bottom, held.bottom);
        }
        return found;
    }

    [[nodiscard]] auto any_owned() const -> bool {
        return any_;
    }

private:
    struct node {
        int32 surface = 0;
        int32 bottom  = 0;
        bool owned    = false;
    };

    vec2i corner_{};
    std::vector<node> nodes_;
    bool any_ = false;
};

class network_growth {
public:
    network_growth(
        const relief_noise& relief, const ground_grid& ground, vec2i centre, uint64 seed
    )
        : relief_{&relief}, ground_{&ground}, centre_{centre}, dice_{seed} {}

    [[nodiscard]] auto grow() -> std::optional<cave_network> {
        bool entered = false;
        for (int32 attempt = 0; attempt < entry_attempts && !entered; ++attempt) {
            entered = open_entry_();
        }
        if (!entered) {
            return std::nullopt;
        }
        const int32 wanted = dice_.whole(6, 13);
        for (int32 attempt = 0; attempt < wanted * 10 && std::ssize(made_.rooms) < wanted;
             ++attempt) {
            grow_room_();
        }
        const float32 branching = relief_->params().cave_branching;
        const int32 loops       = static_cast<int32>(
            std::lround(2.0F * branching * static_cast<float32>(dice_.whole(1, 3)))
        );
        for (int32 attempt = 0, closed = 0; attempt < 12 && closed < loops; ++attempt) {
            closed += close_loop_() ? 1 : 0;
        }
        if (dice_.unit() < branching) {
            for (int32 attempt = 0; attempt < entry_attempts / 4; ++attempt) {
                if (open_second_()) {
                    break;
                }
            }
        }
        return std::move(made_);
    }

private:
    static constexpr int32 entry_attempts = 96;
    static constexpr int32 roof_margin    = 5;
    static constexpr int32 open_run       = 44;
    static constexpr int32 gap            = 3;

    struct trail_point {
        vec3i at{};
        int32 radius = 0;
        int32 height = 0;
    };

    [[nodiscard]] auto headroom_(
        int32 x, int32 z, int32 floor, int32 height, int32 dip
    ) const -> bool {
        const auto layer = ground_->at(x, z);
        if (!layer) {
            return false;
        }
        const auto& params = relief_->params();
        const int32 lowest = std::max(
            {layer->bottom + 4,
             layer->roof - (params.dungeon_depth_chunks * chunk_side),
             params.world_bottom_y + params.bedrock_thickness + 4}
        );
        return floor + height + roof_margin <= layer->roof && floor - dip >= lowest;
    }

    [[nodiscard]] auto holds_floor_(
        int32 x, int32 z, int32 floor
    ) const -> bool {
        if (!ground_->at(x, z)) {
            return false;
        }
        const auto surface = relief_->surface_height_at(x, z);
        return surface && *surface >= floor - 1;
    }

    [[nodiscard]] auto fits_(
        const cave_room& room
    ) const -> bool {
        const int32 reach = swollen(room.radius, cave_network::room_swell);
        const int32 rise  = swollen(room.height, cave_network::room_swell);
        if (std::abs(room.floor.x - centre_.x) + reach > cave_planner::network_half ||
            std::abs(room.floor.z - centre_.y) + reach > cave_planner::network_half) {
            return false;
        }
        for (int32 z = -1; z <= 1; ++z) {
            for (int32 x = -1; x <= 1; ++x) {
                if (!headroom_(
                        room.floor.x + (x * reach),
                        room.floor.z + (z * reach),
                        room.floor.y,
                        rise,
                        cave_network::room_dip
                    )) {
                    return false;
                }
            }
        }
        const plan_box box = box_of(room);
        const vec3i pad{gap, gap + 1, gap};
        return std::ranges::none_of(
                   made_.rooms,
                   [&](const auto& other) {
                       return box_of(other).meets(box.low - pad, box.high + pad);
                   }
               ) &&
            std::ranges::none_of(trail_, [&](const trail_point& other) {
                   return plan_box{
                       .low  = other.at - vec3i{other.radius, 0, other.radius},
                       .high = other.at + vec3i{other.radius, other.height, other.radius},
                   }
                       .meets(box.low - pad, box.high + pad);
               });
    }

    [[nodiscard]] static auto door_of_(
        const cave_room& room, vec2f way
    ) -> vec3i {
        const auto reach = static_cast<float32>(swollen(room.radius, cave_network::room_swell) + 2);
        return room.floor +
            vec3i{
                static_cast<int32>(std::lround(way.x * reach)),
                0,
                static_cast<int32>(std::lround(way.y * reach)),
            };
    }

    [[nodiscard]] static auto flat_length_(
        vec3i a, vec3i b
    ) -> float32 {
        const auto dx = static_cast<float32>(b.x - a.x);
        const auto dz = static_cast<float32>(b.z - a.z);
        return std::sqrt((dx * dx) + (dz * dz));
    }

    [[nodiscard]] auto winding_(
        vec3i from, vec3i to
    ) -> std::vector<vec3i> {
        const float32 length = flat_length_(from, to);
        const int32 bends    = length < 24.0F ? 0 : (length < 48.0F ? 1 : 2);
        const vec2f side{
            -static_cast<float32>(to.z - from.z) / std::max(length, 1.0F),
            static_cast<float32>(to.x - from.x) / std::max(length, 1.0F),
        };
        std::vector<vec3i> path{from};
        for (int32 bend = 1; bend <= bends; ++bend) {
            const float32 share = static_cast<float32>(bend) / static_cast<float32>(bends + 1);
            const float32 aside = dice_.between(-0.16F, 0.16F) * length;
            path.push_back({
                static_cast<int32>(std::lround(
                    std::lerp(static_cast<float32>(from.x), static_cast<float32>(to.x), share) +
                    (side.x * aside)
                )),
                0,
                static_cast<int32>(std::lround(
                    std::lerp(static_cast<float32>(from.z), static_cast<float32>(to.z), share) +
                    (side.y * aside)
                )),
            });
        }
        path.push_back(to);
        float32 whole = 0.0F;
        for (std::size_t at = 0; at + 1 < path.size(); ++at) {
            whole += flat_length_(path[at], path[at + 1]);
        }
        float32 passed = 0.0F;
        for (std::size_t at = 1; at + 1 < path.size(); ++at) {
            passed += flat_length_(path[at - 1], path[at]);
            path[at].y = static_cast<int32>(std::lround(
                std::lerp(static_cast<float32>(from.y), static_cast<float32>(to.y), passed / whole)
            ));
        }
        return path;
    }

    [[nodiscard]] static auto gentle_(
        std::span<const vec3i> path
    ) -> bool {
        for (std::size_t at = 0; at + 1 < path.size(); ++at) {
            const float32 length = flat_length_(path[at], path[at + 1]);
            const auto rise      = static_cast<float32>(std::abs(path[at + 1].y - path[at].y));
            if (rise > cave_network::steepest * length) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] auto trail_of_(
        std::span<const vec3i> path, int32 radius, int32 height
    ) const -> std::vector<trail_point> {
        std::vector<trail_point> points;
        for (std::size_t at = 0; at + 1 < path.size(); ++at) {
            const float32 length = flat_length_(path[at], path[at + 1]);
            const auto steps     = std::max(1, static_cast<int32>(std::ceil(length / 4.0F)));
            for (int32 step = 0; step <= steps; ++step) {
                const float32 share = static_cast<float32>(step) / static_cast<float32>(steps);
                const auto mix      = [share](int32 a, int32 b) {
                    return static_cast<int32>(std::lround(
                        std::lerp(static_cast<float32>(a), static_cast<float32>(b), share)
                    ));
                };
                points.push_back({
                    .at =
                        {mix(path[at].x, path[at + 1].x),
                         mix(path[at].y, path[at + 1].y),
                         mix(path[at].z, path[at + 1].z)},
                    .radius = radius,
                    .height = height,
                });
            }
        }
        return points;
    }

    [[nodiscard]] auto clear_(
        std::span<const trail_point> points, int32 from, int32 to, int32 free_run
    ) const -> bool {
        const vec3i start = points.front().at;
        for (const trail_point& point : points) {
            const bool open = flat_length_(start, point.at) < static_cast<float32>(free_run);
            for (const vec2i aside :
                 {vec2i{0, 0}, vec2i{1, 0}, vec2i{-1, 0}, vec2i{0, 1}, vec2i{0, -1}}) {
                const int32 reach = open ? cave_network::passable.width : point.radius;
                const int32 x     = point.at.x + (aside.x * reach);
                const int32 z     = point.at.z + (aside.y * reach);
                if (open ? !holds_floor_(x, z, point.at.y) :
                           !headroom_(x, z, point.at.y, point.height, 0)) {
                    return false;
                }
            }
            const vec3i low = point.at - vec3i{point.radius + gap, gap + 1, point.radius + gap};
            const vec3i high =
                point.at + vec3i{point.radius + gap, point.height + gap + 1, point.radius + gap};
            for (int32 room = 0; room < static_cast<int32>(std::ssize(made_.rooms)); ++room) {
                if (room != from && room != to &&
                    box_of(made_.rooms[static_cast<std::size_t>(room)]).meets(low, high)) {
                    return false;
                }
            }
            for (const trail_point& other : trail_) {
                const float32 reach = static_cast<float32>(point.radius + other.radius + gap);
                if (other.at.y <= high.y && other.at.y + other.height >= low.y &&
                    flat_length_(point.at, other.at) < reach) {
                    return false;
                }
            }
        }
        return true;
    }

    [[nodiscard]] auto keep_(
        cave_passage passage, vec3i first_door, vec3i last_door, int32 free_run
    ) -> bool {
        const int32 radius = swollen(passage.radius, cave_network::passage_swell);
        const int32 height = swollen(passage.height, cave_network::passage_swell);
        auto points        = trail_of_(passage.path, radius, height);
        if (!gentle_(passage.path) || !clear_(points, passage.from, passage.to, free_run)) {
            return false;
        }
        if (passage.from != cave_passage::open_sky) {
            passage.path.insert(
                passage.path.begin(),
                {made_.rooms[static_cast<std::size_t>(passage.from)].floor.x,
                 first_door.y,
                 made_.rooms[static_cast<std::size_t>(passage.from)].floor.z}
            );
        }
        const vec3i goal = made_.rooms[static_cast<std::size_t>(passage.to)].floor;
        passage.path.push_back({goal.x, last_door.y, goal.z});
        trail_.insert(trail_.end(), points.begin(), points.end());
        made_.passages.push_back(std::move(passage));
        return true;
    }

    [[nodiscard]] auto new_passage_(
        int32 from, int32 to
    ) -> cave_passage {
        return {
            .from   = from,
            .to     = to,
            .radius = cave_network::least_radius + (dice_.unit() < 0.4F ? 1 : 0),
            .height = cave_network::least_height + dice_.whole(0, 1),
        };
    }

    [[nodiscard]] auto new_room_() -> cave_room {
        const float32 size = dice_.unit();
        return {
            .floor  = {},
            .radius = 8 + static_cast<int32>(size * size * 14.0F),
            .height = 8 + static_cast<int32>(size * 7.0F),
        };
    }

    [[nodiscard]] auto heading_() -> vec2f {
        const float32 angle = dice_.between(0.0F, 6.2831853F);
        return {std::cos(angle), std::sin(angle)};
    }

    [[nodiscard]] auto mouth_(
        vec2i at, vec2f way
    ) const -> std::optional<vec3i> {
        const int32 clearing = relief_->params().spawn_clearing;
        if (std::max(std::abs(at.x), std::abs(at.y)) < clearing || !ground_->at(at.x, at.y)) {
            return std::nullopt;
        }
        const auto surface = relief_->surface_height_at(at.x, at.y);
        if (!surface) {
            return std::nullopt;
        }
        for (int32 back = 2; back <= 14; back += 2) {
            const auto behind = relief_->surface_height_at(
                at.x - static_cast<int32>(std::lround(way.x * static_cast<float32>(back))),
                at.y - static_cast<int32>(std::lround(way.y * static_cast<float32>(back)))
            );
            if (!behind || *behind > *surface || *behind < *surface - back) {
                return std::nullopt;
            }
        }
        return vec3i{at.x, *surface + 1, at.y};
    }

    [[nodiscard]] auto open_entry_() -> bool {
        const auto half = static_cast<float32>(cave_planner::network_half);
        const vec2i at  = centre_ +
            vec2i{
                static_cast<int32>(dice_.between(-0.8F, 0.8F) * half),
                static_cast<int32>(dice_.between(-0.8F, 0.8F) * half)
            };
        const vec2f way  = heading_();
        const auto mouth = mouth_(at, way);
        if (!mouth) {
            return false;
        }
        const float32 length = dice_.between(56.0F, 92.0F);
        const float32 slope  = dice_.between(0.4F, 0.5F);
        cave_room room       = new_room_();
        const vec3i door     = *mouth +
            vec3i{
                static_cast<int32>(std::lround(way.x * length)),
                -static_cast<int32>(length * slope),
                static_cast<int32>(std::lround(way.y * length))
            };
        const auto reach = static_cast<float32>(swollen(room.radius, cave_network::room_swell) + 2);
        room.floor       = door +
            vec3i{
                static_cast<int32>(std::lround(way.x * reach)),
                0,
                static_cast<int32>(std::lround(way.y * reach))
            };
        if (!fits_(room)) {
            return false;
        }
        cave_passage passage = new_passage_(cave_passage::open_sky, 0);
        passage.path         = winding_(*mouth, door);
        made_.rooms.push_back(room);
        if (!keep_(std::move(passage), *mouth, door, open_run)) {
            made_.rooms.pop_back();
            return false;
        }
        return true;
    }

    [[nodiscard]] auto start_room_(
        int32 last
    ) -> int32 {
        const auto [earlier, later] = std::minmax({dice_.whole(0, last), dice_.whole(0, last)});
        const float32 bias          = (2.0F * relief_->params().cave_branching) - 1.0F;
        const int32 target          = bias < 0.0F ? last : earlier;
        return later +
            static_cast<int32>(std::lround(static_cast<float32>(target - later) * std::abs(bias)));
    }

    auto grow_room_() -> void {
        const auto count      = static_cast<int32>(std::ssize(made_.rooms));
        const int32 from      = start_room_(count - 1);
        const cave_room start = made_.rooms[static_cast<std::size_t>(from)];
        const vec2f way       = heading_();
        const vec3i first     = door_of_(start, way);
        const float32 length  = dice_.between(18.0F, 60.0F);
        const float32 slope   = dice_.between(-0.5F, 0.2F);
        cave_room room        = new_room_();
        const vec3i last      = first +
            vec3i{
                static_cast<int32>(std::lround(way.x * length)),
                static_cast<int32>(length * slope),
                static_cast<int32>(std::lround(way.y * length))
            };
        const auto reach = static_cast<float32>(swollen(room.radius, cave_network::room_swell) + 2);
        room.floor       = last +
            vec3i{
                static_cast<int32>(std::lround(way.x * reach)),
                0,
                static_cast<int32>(std::lround(way.y * reach))
            };
        if (!fits_(room)) {
            return;
        }
        cave_passage passage = new_passage_(from, count);
        passage.path         = winding_(first, last);
        made_.rooms.push_back(room);
        if (!keep_(std::move(passage), first, last, 0)) {
            made_.rooms.pop_back();
        }
    }

    [[nodiscard]] auto close_loop_() -> bool {
        const auto count = static_cast<int32>(std::ssize(made_.rooms));
        const int32 a    = dice_.whole(0, count - 1);
        const int32 b    = dice_.whole(0, count - 1);
        const bool known = std::ranges::any_of(made_.passages, [&](const auto& passage) {
            return (passage.from == a && passage.to == b) || (passage.from == b && passage.to == a);
        });
        if (a == b || known) {
            return false;
        }
        const cave_room& from = made_.rooms[static_cast<std::size_t>(a)];
        const cave_room& to   = made_.rooms[static_cast<std::size_t>(b)];
        const float32 length  = flat_length_(from.floor, to.floor);
        if (length < 1.0F || length > 130.0F) {
            return false;
        }
        const vec2f way{
            static_cast<float32>(to.floor.x - from.floor.x) / length,
            static_cast<float32>(to.floor.z - from.floor.z) / length,
        };
        const vec3i first = door_of_(from, way);
        const vec3i last  = door_of_(to, {-way.x, -way.y});
        cave_passage loop = new_passage_(a, b);
        loop.path         = winding_(first, last);
        return keep_(std::move(loop), first, last, 0);
    }

    [[nodiscard]] auto open_second_() -> bool {
        const auto count      = static_cast<int32>(std::ssize(made_.rooms));
        const int32 to        = dice_.whole(0, count - 1);
        const cave_room& goal = made_.rooms[static_cast<std::size_t>(to)];
        const vec2f way       = heading_();
        const vec3i door      = door_of_(goal, {-way.x, -way.y});
        const auto layer      = ground_->at(door.x, door.z);
        if (!layer) {
            return false;
        }
        const float32 length = static_cast<float32>(layer->roof - door.y) / 0.45F;
        if (length < 40.0F || length > 200.0F) {
            return false;
        }
        const vec2i at{
            door.x - static_cast<int32>(std::lround(way.x * length)),
            door.z - static_cast<int32>(std::lround(way.y * length)),
        };
        const auto mouth = mouth_(at, way);
        if (!mouth) {
            return false;
        }
        cave_passage passage = new_passage_(cave_passage::open_sky, to);
        passage.path         = winding_(*mouth, door);
        return keep_(std::move(passage), *mouth, door, open_run);
    }

    const relief_noise* relief_;
    const ground_grid* ground_;
    vec2i centre_{};
    dice dice_;
    cave_network made_{};
    std::vector<trail_point> trail_{};
};

auto mouth_patch(
    const cave_passage& passage
) -> ::vw::content::ground_patch {
    const vec3i start = passage.path.front();
    vec2i low{start.x, start.z};
    vec2i high = low;
    for (const vec3i at : passage.path) {
        const bool shallow = start.y - at.y < 24;
        if (shallow) {
            low  = {std::min(low.x, at.x), std::min(low.y, at.z)};
            high = {std::max(high.x, at.x), std::max(high.y, at.z)};
        }
    }
    const vec2i pad{8, 8};
    return {.low = low - pad, .high = high + pad, .level = std::nullopt, .blend = 0};
}

}  // namespace

auto cave_network::bounds() const -> plan_box {
    plan_box all = box_of(rooms.front());
    for (const auto& room : rooms) {
        all = join(all, box_of(room));
    }
    for (const auto& passage : passages) {
        all = join(all, box_of(passage));
    }
    return all;
}

auto cave_network::linked_to_sky() const -> bool {
    std::vector<bool> reached(rooms.size(), false);
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& passage : passages) {
            const auto to   = static_cast<std::size_t>(passage.to);
            const bool from = passage.from == cave_passage::open_sky ||
                reached[static_cast<std::size_t>(passage.from)];
            if (from && !reached[to]) {
                reached[to] = true;
                grew        = true;
            } else if (reached[to] && !from) {
                reached[static_cast<std::size_t>(passage.from)] = true;
                grew                                            = true;
            }
        }
    }
    return !rooms.empty() && std::ranges::all_of(reached, std::identity{});
}

auto pack_network(
    const cave_network& network, uint64 seed
) -> placed_object {
    placed_object object{
        .kind = std::string{cave_object}, .seed = seed, .bounds = network.bounds()
    };
    auto& out      = object.numbers;
    const auto put = [&out](vec3i at) { out.insert(out.end(), {at.x, at.y, at.z}); };
    out.insert(
        out.end(),
        {packed_layout,
         static_cast<int32>(network.rooms.size()),
         static_cast<int32>(network.passages.size())}
    );
    for (const auto& room : network.rooms) {
        put(room.floor);
        out.insert(out.end(), {room.radius, room.height});
    }
    for (const auto& passage : network.passages) {
        out.insert(
            out.end(),
            {passage.from,
             passage.to,
             passage.radius,
             passage.height,
             static_cast<int32>(passage.path.size())}
        );
        for (const vec3i at : passage.path) {
            put(at);
        }
    }
    return object;
}

auto unpack_network(
    const placed_object& object
) -> std::optional<cave_network> {
    std::span<const int32> left{object.numbers};
    bool broken     = false;
    const auto take = [&]() -> int32 {
        if (left.empty()) {
            broken = true;
            return 0;
        }
        const int32 value = left.front();
        left              = left.subspan(1);
        return value;
    };
    const auto place = [&]() -> vec3i {
        const int32 x = take();
        const int32 y = take();
        const int32 z = take();
        return {x, y, z};
    };
    if (object.kind != cave_object || take() != packed_layout) {
        return std::nullopt;
    }
    const int32 rooms    = take();
    const int32 passages = take();
    cave_network network;
    for (int32 at = 0; at < rooms && !broken; ++at) {
        cave_room room{.floor = place()};
        room.radius = take();
        room.height = take();
        broken      = broken || room.radius <= 0 || room.height <= 0;
        network.rooms.push_back(room);
    }
    for (int32 at = 0; at < passages && !broken; ++at) {
        cave_passage passage;
        passage.from       = take();
        passage.to         = take();
        passage.radius     = take();
        passage.height     = take();
        const int32 points = take();
        for (int32 point = 0; point < points && !broken; ++point) {
            passage.path.push_back(place());
        }
        broken = broken || passage.radius <= 0 || passage.height <= 0 || points < 2 ||
            passage.from < cave_passage::open_sky || passage.from >= rooms || passage.to < 0 ||
            passage.to >= rooms;
        network.passages.push_back(std::move(passage));
    }
    if (broken || !left.empty() || network.rooms.empty()) {
        return std::nullopt;
    }
    return network;
}

auto cave_builder::shape_of(
    const placed_object& object
) const -> std::shared_ptr<const ecs::object_shape> {
    auto network = unpack_network(object);
    return network ? std::make_shared<const cave_shape>(std::move(*network), object.seed) : nullptr;
}

cave_planner::cave_planner(
    const relief_noise& relief
)
    : relief_{&relief} {}

auto cave_planner::plan(
    ::vw::content::region_plan& plan
) const -> void {
    const auto cell       = region_registry::cell_of(plan.region);
    const float32 density = relief_->params().cave_density;
    if (!cell || density <= 0.0F) {
        return;
    }
    const auto& layout = relief_->get_regions();
    const auto& map    = layout.map();
    const auto* region = layout.info(plan.region);
    if (relief_->settings().prototype && !region)
        return;
    const auto half_region = static_cast<int32>(map.get_params().spacing_voxels);
    const int32 rings      = (half_region + network_spacing - 1) / network_spacing;
    const auto populate    = [&](vec2i site, ::vw::content::region_id member) {
        for (int32 gz = -rings; gz <= rings; ++gz) {
            for (int32 gx = -rings; gx <= rings; ++gx) {
                dice pick{
                    (static_cast<uint64>(relief_->settings().seed) << 32U) ^
                    (static_cast<uint64>(member) << 16U) ^
                    static_cast<uint64>(((gz + rings) * ((2 * rings) + 1)) + gx + rings)
                };
                const uint64 seed = pick.bits();
                if (pick.unit() > density) {
                    continue;
                }
                const vec2i centre{
                    site.x + (gx * network_spacing),
                    site.y + (gz * network_spacing),
                };
                if (layout.primary_at(centre.x, centre.y) != member) {
                    continue;
                }
                const ground_grid ground{*relief_, centre, plan.region};
                auto network = network_growth{*relief_, ground, centre, seed}.grow();
                if (!network) {
                    continue;
                }
                const auto bounds = network->bounds();
                if (std::ranges::any_of(plan.objects, [&](const placed_object& other) {
                        return (region || other.kind != cave_object) &&
                            other.bounds.meets(bounds.low - vec3i{8}, bounds.high + vec3i{8});
                    })) {
                    continue;
                }
                for (const auto& passage : network->passages) {
                    if (passage.from == cave_passage::open_sky) {
                        plan.ground.push_back(mouth_patch(passage));
                    }
                }
                plan.objects.push_back(pack_network(*network, seed));
            }
        }
    };
    if (region) {
        for (const auto member : region->members)
            populate(layout.cell_info(member)->centre, member);
    } else {
        const auto [x, z] = map.site_of(*cell);
        populate({static_cast<int32>(x), static_cast<int32>(z)}, plan.region);
    }
}

}  // namespace vw::game
