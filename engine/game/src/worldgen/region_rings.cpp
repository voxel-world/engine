module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;

namespace vw::game {

namespace {
using ::vw::content::region_cell_voxels;
using ::vw::content::region_id;
using ::vw::content::void_region;

constexpr int32 world_half =
    ::vw::content::world_tiles_side * ::vw::content::region_raster_side / 2;
constexpr int32 core  = region_map::core_half_voxels / region_cell_voxels;
constexpr int32 slots = 9;

auto sample_unit(
    uint32 seed, uint32 key, uint32 stream
) -> float64 {
    uint32 value = (seed * 0x85ebca6bU) ^ (key * 0x9e3779b9U) ^ (stream * 0x165667b1U);
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;
    value ^= value >> 16;
    return static_cast<float64>(value) / 4294967296.0;
}

auto address_id(
    region_address address
) -> region_id {
    const auto home = region_registry::id_of({});
    if (!address.ring)
        return home;
    const auto offset = 1 + slots * address.ring * (address.ring - 1) / 2 + address.sector;
    return static_cast<region_id>(offset >= home ? offset + 1 : offset);
}

auto sector_count(
    const region_map::params& p, int32 ring
) -> int32 {
    const auto variation = (sample_unit(p.seed, ring, 1) - 0.5) * 3.0 * p.count_variation;
    return std::clamp(
        static_cast<int32>(std::lround((p.ring_density + variation) * ring)), 4 * ring, slots * ring
    );
}

auto ring_centre(
    const region_map::params& p, region_address address, int32 count
) -> vec2i {
    const auto id    = address_id(address);
    const auto phase = sample_unit(p.seed, address.ring, 2) - 0.5;
    const auto shift = (sample_unit(p.seed, id, 3) - 0.5) * p.jitter;
    const auto theta =
        (address.sector + phase + shift) * (2.0 * std::numbers::pi_v<float64> / count);
    const auto radius = (address.ring + (sample_unit(p.seed, id, 4) - 0.5) * p.radial_jitter) *
        p.spacing_voxels / region_cell_voxels;
    return {
        static_cast<int32>(std::lround(std::cos(theta) * radius)),
        static_cast<int32>(std::lround(std::sin(theta) * radius))
    };
}

struct shape {
    float32 axis_x;
    float32 axis_z;
    float32 along;
    float32 across;
    float32 bend;

    shape(
        const region_map::params& params, region_id id
    ) {
        const auto angle   = sample_unit(params.seed, id, 5) * std::numbers::pi_v<float64>;
        axis_x             = static_cast<float32>(std::cos(angle));
        axis_z             = static_cast<float32>(std::sin(angle));
        const auto stretch = 1.0 + params.stretch * (0.2 + 1.6 * sample_unit(params.seed, id, 6));
        const auto scale   = 1.0 + params.size_variation * (sample_unit(params.seed, id, 7) - 0.5);
        along              = static_cast<float32>(1.0 / (stretch * scale * scale));
        across             = static_cast<float32>(stretch / (scale * scale));
        bend = static_cast<float32>(params.bend * (sample_unit(params.seed, id, 8) - 0.5) * 2.8);
    }

    auto cost(
        float32 dx, float32 dz, vec2f warp
    ) const -> float32 {
        const auto excess = std::max(0.0F, dx * dx + dz * dz - 0.64F);
        const auto x      = dx + warp.x;
        const auto z      = dz + warp.y;
        const auto u      = x * axis_x + z * axis_z;
        const auto v      = z * axis_x - x * axis_z + bend * u * u;
        return u * u * along + v * v * across + excess * excess * 3.0F;
    }
};

struct border {
    uint16 a;
    uint16 b;
    uint32 length;
};

class ring_builder {
public:
    ring_builder(
        const region_map::params& params,
        std::optional<int32> radius,
        std::optional<region_window> window
    )
        : p_{params}
        , spacing_{params.spacing_voxels / region_cell_voxels}
        , visible_{radius.value_or(region_registry::cell_reach)}
        , cells_(1) {
        const auto reach = window ?
            std::max(window->last.x - window->first.x, window->last.y - window->first.y) / 2 + 1.0 :
            visible_ * spacing_;
        half_  = std::min(world_half, static_cast<int32>(std::ceil(reach + 8.0 * spacing_)));
        width_ = 2 * half_;
        if (window) {
            const auto clamp = [&](int32 a, int32 b) {
                return std::clamp(std::midpoint(a, b), half_ - world_half, world_half - half_);
            };
            centre_ = {
                clamp(window->first.x, window->last.x), clamp(window->first.y, window->last.y)
            };
        }
        raster_.resize(static_cast<std::size_t>(width_) * width_);
    }

    auto build() -> region_partition {
        place_sites_();
        grow_();
        const auto borders = contacts_();
        merge_(borders);
        return partition_(borders);
    }

private:
    auto index_(
        vec2i point
    ) const -> int32 {
        return (point.y + half_) * width_ + point.x + half_;
    }

    auto place_sites_() -> void {
        constexpr int32 pitch = 2 * core;
        constexpr int32 side  = (2 * world_half + pitch - 1) / pitch;
        std::vector<vec2i> occupied(static_cast<std::size_t>(side * side), vec2i{world_half * 3});
        const auto place = [&](region_address address, vec2i centre) {
            if (std::abs(centre.x) > world_half - core || std::abs(centre.y) > world_half - core)
                return;
            const auto bin = (centre + vec2i{world_half}) / pitch;
            for (int32 z = std::max(0, bin.y - 1); z <= std::min(side - 1, bin.y + 1); ++z) {
                for (int32 x = std::max(0, bin.x - 1); x <= std::min(side - 1, bin.x + 1); ++x) {
                    const auto delta = occupied[z * side + x] - centre;
                    if (std::abs(delta.x) < pitch && std::abs(delta.y) < pitch)
                        return;
                }
            }
            occupied[bin.y * side + bin.x] = centre;
            const auto offset              = centre - centre_;
            if (std::abs(offset.x) > half_ - core || std::abs(offset.y) > half_ - core)
                return;
            const auto corner = offset - vec2i{core};
            const auto index  = static_cast<uint16>(cells_.size());
            const auto id     = address_id(address);
            cells_.push_back(
                {.id = id, .owner = id, .address = address, .centre = centre * region_cell_voxels}
            );
            for (int32 z = 0; z < core * 2; ++z)
                std::fill_n(raster_.data() + index_(corner + vec2i{0, z}), 2 * core, index);
        };
        place({}, {});
        const auto far_x = std::abs(centre_.x) + half_;
        const auto far_z = std::abs(centre_.y) + half_;
        const auto last  = static_cast<int32>(std::ceil(std::hypot(far_x, far_z) / spacing_ + 0.5));
        for (int32 ring = 1; ring <= last; ++ring) {
            const auto count = sector_count(p_, ring);
            for (int32 sector = 0; sector < count; ++sector) {
                const region_address address{ring, sector};
                place(address, ring_centre(p_, address, count));
            }
        }
    }

    auto preference_() const -> std::vector<uint16> {
        std::vector<vec2f> shifts(raster_.size());
        const perlin_noise noise{p_.seed ^ 0x5bd1e995U};
        const auto strength = p_.warp_voxels / p_.spacing_voxels;
        for (int32 z = -half_; z < half_; ++z) {
            const auto fz = (z + centre_.y + 0.5) * region_cell_voxels * p_.warp_frequency;
            for (int32 x = -half_; x < half_; ++x) {
                const auto at = index_({x, z});
                if (raster_[at] || strength == 0)
                    continue;
                const auto fx = (x + centre_.x + 0.5) * region_cell_voxels * p_.warp_frequency;
                shifts[at]    = {
                    static_cast<float32>(noise.noise2d(fx + 11, fz + 3) * strength),
                    static_cast<float32>(noise.noise2d(fx + 23, fz + 41) * strength)
                };
            }
        }
        const int32 reach = static_cast<int32>(std::ceil(spacing_ * 1.4));
        const auto step   = static_cast<float32>(1.0 / spacing_);
        auto preferred    = raster_;
        std::vector<float32> costs(raster_.size(), std::numeric_limits<float32>::max());
        for (uint16 i = 1; i < cells_.size(); ++i) {
            const auto& cell = cells_[i];
            const shape profile{p_, cell.id};
            const auto c = cell.centre / region_cell_voxels - centre_;
            for (int32 z = std::max(c.y - reach, -half_); z < std::min(c.y + reach, half_); ++z) {
                const auto dz   = (static_cast<float32>(z - c.y) + 0.5F) * step;
                const int32 row = index_({0, z});
                for (int32 x = std::max(c.x - reach, -half_); x < std::min(c.x + reach, half_);
                     ++x) {
                    const auto at = row + x;
                    if (raster_[at])
                        continue;
                    const auto dx   = (static_cast<float32>(x - c.x) + 0.5F) * step;
                    const auto cost = profile.cost(dx, dz, shifts[at]);
                    if (cost < costs[at]) {
                        costs[at]     = cost;
                        preferred[at] = i;
                    }
                }
            }
        }
        return preferred;
    }

    auto grow_() -> void {
        const auto preferred = preference_();
        std::vector<int32> frontier;
        frontier.reserve(raster_.size());
        for (int32 at = 0; at < width_ * width_; ++at)
            if (raster_[at])
                frontier.push_back(at);
        const auto expand = [&](bool gaps) {
            for (std::size_t i = 0; i < frontier.size(); ++i) {
                const auto at    = frontier[i];
                const auto visit = [&](int32 next) {
                    if (!raster_[next] && (gaps || preferred[next] == raster_[at])) {
                        raster_[next] = raster_[at];
                        frontier.push_back(next);
                    }
                };
                if (at % width_ > 0)
                    visit(at - 1);
                if (at % width_ + 1 < width_)
                    visit(at + 1);
                if (at >= width_)
                    visit(at - width_);
                if (at + width_ < width_ * width_)
                    visit(at + width_);
            }
        };
        expand(false);
        if (frontier.size() != raster_.size())
            expand(true);
    }

    auto contacts_() -> std::vector<border> {
        std::vector<uint32> edges;
        const auto note = [&](uint32 a, uint32 b) {
            if (a != b)
                edges.push_back((std::min(a, b) << 16) | std::max(a, b));
        };
        for (int32 at = 0; at < width_ * width_; ++at) {
            const auto index = raster_[at];
            ++cells_[index].area;
            if (at % width_)
                note(index, raster_[at - 1]);
            if (at >= width_)
                note(index, raster_[at - width_]);
        }
        std::ranges::sort(edges);
        std::vector<border> borders;
        for (std::size_t begin = 0; begin < edges.size();) {
            const auto edge = edges[begin];
            auto end        = begin + 1;
            while (end < edges.size() && edges[end] == edge)
                ++end;
            borders.push_back(
                {static_cast<uint16>(edge >> 16),
                 static_cast<uint16>(edge & 0xFFFFU),
                 static_cast<uint32>(end - begin)}
            );
            begin = end;
        }
        return borders;
    }

    auto merge_(
        std::span<const border> borders
    ) -> void {
        const auto limit = std::clamp(p_.merge_limit, 1, 3);
        if (limit == 1 || p_.merge_chance <= 0)
            return;
        struct group {
            uint16 root;
            int32 outer;
            uint32 area;
            int32 size       = 1;
            uint16 choice    = 0;
            float64 priority = -1;
        };
        std::vector<group> groups;
        for (uint16 i = 0; i < cells_.size(); ++i)
            groups.push_back({i, cells_[i].address.ring, cells_[i].area});
        const float64 max_area = 4.5 * spacing_ * spacing_;
        const auto threshold   = static_cast<uint32>(std::max(3.0, std::ceil(spacing_ * 0.13)));
        for (int32 round = 1; round < limit; ++round) {
            for (auto& g : groups) {
                g.choice   = 0;
                g.priority = -1;
            }
            for (const auto& edge : borders) {
                if (edge.length < threshold || cells_[edge.a].address.ring == 0)
                    continue;
                const auto a = groups[edge.a].root;
                const auto b = groups[edge.b].root;
                if (a == b)
                    continue;
                auto& left  = groups[a];
                auto& right = groups[b];
                if (left.size + right.size > limit || left.area + right.area > max_area)
                    continue;
                const auto low  = std::min(cells_[a].address.ring, cells_[b].address.ring);
                const auto high = std::max(left.outer, right.outer);
                if (high - low > 1)
                    continue;
                const auto key = (static_cast<uint32>(cells_[edge.a].id) << 16) | cells_[edge.b].id;
                const bool cross  = cells_[edge.a].address.ring != cells_[edge.b].address.ring;
                const auto chance = p_.merge_chance * (cross ? p_.cross_ring_merge : 1.0);
                if ((left.size + right.size == 3 && sample_unit(p_.seed, key, 12) >= 0.32) ||
                    sample_unit(p_.seed, key, 10) >= chance)
                    continue;
                const auto priority = sample_unit(p_.seed, key, 11);
                if (priority > left.priority) {
                    left.choice   = b;
                    left.priority = priority;
                }
                if (priority > right.priority) {
                    right.choice   = a;
                    right.priority = priority;
                }
            }
            for (uint16 i = 1; i < groups.size(); ++i) {
                auto& group      = groups[i];
                const auto other = group.choice;
                if (i >= other || groups[other].choice != i)
                    continue;
                group.size += groups[other].size;
                group.area += groups[other].area;
                group.outer        = std::max(group.outer, groups[other].outer);
                groups[other].root = i;
            }
            for (auto& g : groups)
                g.root = groups[g.root].root;
        }
        for (std::size_t i = 1; i < cells_.size(); ++i)
            cells_[i].owner = cells_[groups[i].root].id;
    }

    auto partition_(
        std::span<const border> borders
    ) -> region_partition {
        region_partition out;
        out.half          = half_;
        out.centre        = centre_;
        const auto max_id = std::ranges::max_element(cells_, {}, &region_cell::id)->id;
        out.region_index.resize(static_cast<std::size_t>(max_id) + 1);
        out.cell_index.resize(out.region_index.size());
        for (const auto& cell : cells_) {
            if (!cell.id)
                continue;
            if (cell.owner == cell.id && cell.address.ring <= visible_) {
                out.regions.push_back({.id = cell.id, .address = cell.address});
                out.region_index[cell.id] = static_cast<uint16>(out.regions.size());
            }
            const auto idx = out.region_index[cell.owner];
            if (!idx)
                continue;
            auto& region = out.regions[idx - 1];
            region.members.push_back(cell.id);
            region.area += cell.area;
            region.difficulty += static_cast<float64>(cell.area) * cell.address.ring;
            out.cells.push_back(cell);
            out.cell_index[cell.id] = static_cast<uint16>(out.cells.size());
        }
        for (const auto& edge : borders) {
            const auto a = cells_[edge.a].owner;
            const auto b = cells_[edge.b].owner;
            if (a == b || !out.region_index[a] || !out.region_index[b])
                continue;
            out.regions[out.region_index[a] - 1].neighbours.push_back(b);
            out.regions[out.region_index[b] - 1].neighbours.push_back(a);
        }
        for (auto& region : out.regions) {
            region.difficulty /= region.area;
            auto& near = region.neighbours;
            std::ranges::sort(near);
            near.erase(std::ranges::unique(near).begin(), near.end());
        }
        for (int32 z = -half_; z < half_; ++z) {
            for (int32 x = -half_; x < half_; ++x) {
                auto& entry   = raster_[index_({x, z})];
                const auto id = cells_[entry].id;
                entry         = out.cell_index[id] ? id : void_region;
                if (entry && visible_ < region_registry::cell_reach)
                    out.extent = std::max({out.extent, -x, x + 1, -z, z + 1});
            }
        }
        if (visible_ >= region_registry::cell_reach)
            out.extent = world_half;
        out.raster = std::move(raster_);
        return out;
    }

    const region_map::params& p_;
    float64 spacing_;
    int32 visible_;
    vec2i centre_{};
    int32 half_;
    int32 width_;
    std::vector<uint16> raster_;
    std::vector<region_cell> cells_;
};

}  // namespace

auto build_region_partition(
    const region_map::params& params,
    std::optional<int32> radius,
    std::optional<region_window> window
) -> region_partition {
    return ring_builder{params, radius, window}.build();
}

auto region_partition::primary(
    vec2i pixel
) const -> region_id {
    pixel = pixel - centre;
    if (pixel.x < -half || pixel.x >= half || pixel.y < -half || pixel.y >= half)
        return void_region;
    return raster[(pixel.y + half) * 2 * half + pixel.x + half];
}

auto region_partition::owner(
    vec2i pixel
) const -> region_id {
    const auto id = primary(pixel);
    return id ? cells[cell_index[id] - 1].owner : void_region;
}

auto region_partition::cell_info(
    region_id id
) const -> const region_cell* {
    if (id >= cell_index.size() || !cell_index[id])
        return nullptr;
    return &cells[cell_index[id] - 1];
}

auto region_partition::info(
    region_id id
) const -> const region_info* {
    if (id >= region_index.size() || !region_index[id])
        return nullptr;
    return &regions[region_index[id] - 1];
}

}  // namespace vw::game
