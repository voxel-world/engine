module vw.game.worldgen;

import std;
import vw.core;
import vw.world;

namespace vw::game {

using ::vw::content::region_cell_voxels;
using ::vw::content::region_id;
using ::vw::content::region_raster;
using ::vw::content::region_raster_side;
using ::vw::content::void_region;

namespace {

constexpr int32 search_reach = 2;

auto cell_hash(
    vec2i cell, uint32 seed, uint32 salt
) -> float64 {
    uint32 h = (static_cast<uint32>(cell.x) * 0x27d4eb2dU) ^
        (static_cast<uint32>(cell.y) * 0x165667b1U) ^ (salt * 0x9e3779b9U) ^ (seed * 0x85ebca6bU);
    h ^= h >> 15U;
    h *= 0x2c1b3c6dU;
    h ^= h >> 12U;
    h *= 0x297a2d39U;
    h ^= h >> 15U;
    return static_cast<float64>(h) / 4294967296.0;
}

constexpr int32 world_half = ::vw::content::world_tiles_side * region_raster_side / 2;

auto anchor_pixel(
    int32 cell, float64 spacing
) -> int32 {
    return static_cast<int32>(std::lround(cell * spacing / region_cell_voxels));
}

auto pixel_of(
    float64 x, float64 z
) -> vec2i {
    return {
        static_cast<int32>(std::floor(x / region_cell_voxels)),
        static_cast<int32>(std::floor(z / region_cell_voxels))
    };
}

struct growth_site {
    region_id id;
    vec2i origin;
    float64 x;
    float64 z;
    float64 axis_x;
    float64 axis_z;
    float64 along;
    float64 across;
    float64 bend;

    growth_site(
        const region_map& map, vec2i cell
    )
        : id{region_registry::id_of(cell)}, origin{cell} {
        const auto& p         = map.get_params();
        const auto [sx, sz]   = map.site_of(cell);
        x                     = sx / p.spacing_voxels;
        z                     = sz / p.spacing_voxels;
        const float64 angle   = cell_hash(cell, p.seed, 3) * std::numbers::pi_v<float64>;
        axis_x                = std::cos(angle);
        axis_z                = std::sin(angle);
        const float64 stretch = 1.0 + p.stretch * (0.5 + 1.6 * cell_hash(cell, p.seed, 4));
        const float64 scale   = 1.0 + p.stretch * (cell_hash(cell, p.seed, 5) - 0.5);
        along                 = 1.0 / (stretch * scale * scale);
        across                = stretch / (scale * scale);
        bend                  = p.stretch * (cell_hash(cell, p.seed, 6) - 0.5) * 3.2;
    }

    auto cost(
        float64 px, float64 pz, float64 wx, float64 wz, float64 core
    ) const -> float64 {
        if (px >= std::min<float64>(x, origin.x) - core &&
            px <= std::max<float64>(x, origin.x) + core &&
            pz >= std::min<float64>(z, origin.y) - core &&
            pz <= std::max<float64>(z, origin.y) + core) {
            return -1.0;
        }
        const float64 dx       = wx - x;
        const float64 dz       = wz - z;
        const float64 u        = dx * axis_x + dz * axis_z;
        const float64 v        = dz * axis_x - dx * axis_z + bend * u * u;
        const float64 farthest = std::max(std::abs(px - origin.x), std::abs(pz - origin.y));
        const float64 excess   = std::max(0.0, farthest - 0.72);
        return (u * u * along) + (v * v * across) + (excess * excess * 24.0);
    }
};

auto grow_regions(
    const region_map& map,
    const perlin_noise& warp,
    vec2i low,
    vec2i size,
    vec2i first_site,
    int32 last_site
) -> std::vector<region_id> {
    const auto& p      = map.get_params();
    const float64 core = std::clamp(72.0 / p.spacing_voxels, 0.10, 0.18);
    const auto count   = static_cast<std::size_t>(size.x * size.y);
    std::vector<region_id> ids(count);
    thread_local std::vector<growth_site> sites;
    sites.clear();
    sites.reserve(4);
    thread_local std::vector<int32> queue;
    queue.clear();
    queue.reserve(count);
    for (int32 z = 0; z <= 1; ++z) {
        for (int32 x = 0; x <= 1; ++x) {
            const vec2i cell = first_site + vec2i{x, z};
            if (std::abs(cell.x) > last_site || std::abs(cell.y) > last_site) {
                continue;
            }
            const auto& site      = sites.emplace_back(map, cell);
            constexpr int32 fixed = region_map::core_half_voxels / region_cell_voxels;
            const int32 width     = std::min(size.x, fixed);
            const int32 height    = std::min(size.y, fixed);
            const int32 left      = x == 0 ? 0 : size.x - width;
            const int32 top       = z == 0 ? 0 : size.y - height;
            for (int32 dz = 0; dz < height; ++dz) {
                for (int32 dx = 0; dx < width; ++dx) {
                    const int32 at = (top + dz) * size.x + left + dx;
                    ids[at]        = site.id;
                    queue.push_back(at);
                }
            }
        }
    }

    if (sites.size() == 1) {
        std::ranges::fill(ids, sites.front().id);
        return ids;
    }

    thread_local std::vector<region_id> preferred;
    preferred.resize(count);
    for (int32 z = 0; z < size.y; ++z) {
        for (int32 x = 0; x < size.x; ++x) {
            const int32 at = z * size.x + x;
            if (ids[at] != void_region) {
                continue;
            }
            const float64 vx = (low.x + x + 0.5) * region_cell_voxels;
            const float64 vz = (low.y + z + 0.5) * region_cell_voxels;
            const float64 fx = vx * p.warp_frequency;
            const float64 fz = vz * p.warp_frequency;
            const float64 px = vx / p.spacing_voxels;
            const float64 pz = vz / p.spacing_voxels;
            const float64 wx =
                px + (warp.noise2d(fx + 11.0, fz + 3.0) * p.warp_voxels / p.spacing_voxels);
            const float64 wz =
                pz + (warp.noise2d(fx + 23.0, fz + 41.0) * p.warp_voxels / p.spacing_voxels);
            float64 best = std::numeric_limits<float64>::max();
            for (const auto& site : sites) {
                const float64 cost = site.cost(px, pz, wx, wz, core);
                if (cost < best) {
                    preferred[at] = site.id;
                    best          = cost;
                }
            }
        }
    }

    const auto grow = [&](bool fill_gaps) {
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const int32 at   = queue[i];
            const auto claim = [&](int32 next) {
                if (ids[next] == void_region && (fill_gaps || preferred[next] == ids[at])) {
                    ids[next] = ids[at];
                    queue.push_back(next);
                }
            };
            const int32 x = at % size.x;
            if (x > 0)
                claim(at - 1);
            if (x + 1 < size.x)
                claim(at + 1);
            if (at >= size.x)
                claim(at - size.x);
            if (at + size.x < size.x * size.y)
                claim(at + size.x);
        }
    };
    grow(false);
    if (queue.size() != count) {
        grow(true);
    }
    return ids;
}

}  // namespace

struct region_map::growth_grid {
    struct block {
        mutable std::once_flag built;
        mutable std::vector<region_id> ids;
    };

    int32 last_site;
    int32 side;
    std::vector<int32> cuts;
    std::array<int32, world_half * 2> index{};
    std::vector<block> blocks;

    explicit growth_grid(
        float64 spacing
    )
        : last_site{static_cast<int32>(std::floor(world_half * region_cell_voxels / spacing - 0.4))}
        , side{2 * (last_site + 1)}
        , cuts(static_cast<std::size_t>(side + 1))
        , blocks(static_cast<std::size_t>(side * side)) {
        cuts.front() = -world_half;
        cuts.back()  = world_half;
        for (int32 i = 1; i < side; ++i) {
            cuts[i] = anchor_pixel(i - last_site - 1, spacing);
        }
        for (int32 i = 0; i < side; ++i) {
            std::fill(
                index.begin() + (world_half + cuts[i]),
                index.begin() + (world_half + cuts[i + 1]),
                i
            );
        }
    }

    auto get(
        const region_map& map, int32 x, int32 z
    ) const -> const std::vector<region_id>& {
        const auto& slot = blocks[z * side + x];
        std::call_once(slot.built, [&] {
            const vec2i low{cuts[x], cuts[z]};
            const vec2i size{cuts[x + 1] - low.x, cuts[z + 1] - low.y};
            const vec2i cell{x - last_site - 1, z - last_site - 1};
            slot.ids = grow_regions(map, map.warp_, low, size, cell, last_site);
        });
        return slot.ids;
    }

    auto at(
        const region_map& map, vec2i pixel
    ) const -> region_id {
        if (pixel.x < -world_half || pixel.x >= world_half || pixel.y < -world_half ||
            pixel.y >= world_half) {
            return void_region;
        }
        const int32 x      = index[pixel.x + world_half];
        const int32 z      = index[pixel.y + world_half];
        const int32 offset = (pixel.y - cuts[z]) * (cuts[x + 1] - cuts[x]) + pixel.x - cuts[x];
        return get(map, x, z)[offset];
    }

    auto distance_to_edge(
        const region_map& map, region_id id, float64 x, float64 z
    ) const -> float64 {
        const vec2i centre = pixel_of(x, z);
        float64 closest    = std::numeric_limits<float64>::max();
        const auto inspect = [&](int32 dx, int32 dz) {
            const vec2i pixel = centre + vec2i{dx, dz};
            if (at(map, pixel) == id) {
                return;
            }
            const float64 left = pixel.x * region_cell_voxels;
            const float64 top  = pixel.y * region_cell_voxels;
            const float64 sx   = x - std::clamp(x, left, left + region_cell_voxels);
            const float64 sz   = z - std::clamp(z, top, top + region_cell_voxels);
            closest            = std::min(closest, sx * sx + sz * sz);
        };
        for (int32 r = 1;; ++r) {
            for (int32 i = -r; i < r; ++i) {
                inspect(i, -r);
                inspect(r, i);
                inspect(-i, r);
                inspect(-r, -i);
            }
            const float64 reach = r * region_cell_voxels;
            if (closest <= reach * reach) {
                return std::sqrt(closest);
            }
        }
    }

    auto read(
        const region_map& map,
        const region_registry& registry,
        vec2i first,
        int32 width,
        std::span<region_id> output
    ) const -> void {
        const int32 end_x = std::min(first.x + width, world_half);
        const int32 end_z = std::min(first.y + width, world_half);
        for (int32 z = std::max(first.y, -world_half); z < end_z;) {
            const int32 row    = index[z + world_half];
            const int32 next_z = std::min(end_z, cuts[row + 1]);
            for (int32 x = std::max(first.x, -world_half); x < end_x;) {
                const int32 col    = index[x + world_half];
                const int32 next_x = std::min(end_x, cuts[col + 1]);
                const vec2i cell{col - last_site - 1, row - last_site - 1};
                const vec2i closest{
                    std::clamp(0, cell.x, cell.x + 1), std::clamp(0, cell.y, cell.y + 1)
                };
                if (registry.kind_of(closest) == region_kind::land) {
                    const auto& ids    = get(map, col, row);
                    const int32 stride = cuts[col + 1] - cuts[col];
                    const vec2i farthest{
                        std::max(std::abs(cell.x), std::abs(cell.x + 1)),
                        std::max(std::abs(cell.y), std::abs(cell.y + 1))
                    };
                    const bool whole = registry.kind_of(farthest) == region_kind::land;
                    for (int32 line = z; line < next_z; ++line) {
                        const int32 source = (line - cuts[row]) * stride + x - cuts[col];
                        const int32 target = (line - first.y) * width + x - first.x;
                        if (whole) {
                            std::copy_n(ids.data() + source, next_x - x, output.data() + target);
                            continue;
                        }
                        for (int32 i = 0; i < next_x - x; ++i) {
                            const auto id = ids[source + i];
                            if (registry.describe(id).kind == region_kind::land) {
                                output[target + i] = id;
                            }
                        }
                    }
                }
                x = next_x;
            }
            z = next_z;
        }
    }
};

region_map::region_map(
    params p
)
    : params_{p}, warp_{p.seed ^ 0x5bd1e995U} {
    if (params_.prototype) {
        params_.spacing_voxels =
            std::clamp(std::isfinite(p.spacing_voxels) ? p.spacing_voxels : 256.0, 256.0, 4096.0);
        growth_ = std::make_shared<const growth_grid>(params_.spacing_voxels);
    }
}

auto region_map::site_of(
    vec2i cell
) const -> std::pair<float64, float64> {
    const float64 spread = is_home(cell) ? 0.0 : params_.jitter * (params_.prototype ? 1.08 : 2.0);
    const float64 ox     = (cell_hash(cell, params_.seed, 1) - 0.5) * spread;
    const float64 oz     = (cell_hash(cell, params_.seed, 2) - 0.5) * spread;
    return {
        (static_cast<float64>(cell.x) + ox) * params_.spacing_voxels,
        (static_cast<float64>(cell.y) + oz) * params_.spacing_voxels,
    };
}

auto region_map::anchor_of(
    vec2i cell
) const -> vec2i {
    return vec2i{
               anchor_pixel(cell.x, params_.spacing_voxels),
               anchor_pixel(cell.y, params_.spacing_voxels)
           } *
        region_cell_voxels;
}

auto region_map::cell_at(
    float64 x, float64 z
) const -> vec2i {
    return nearest_(x, z, false).cell;
}

auto region_map::sample(
    float64 x, float64 z
) const -> region_sample {
    return nearest_(x, z, true);
}

auto region_map::nearest_(
    float64 x, float64 z, bool measure_edge
) const -> region_sample {
    if (growth_) {
        const auto id = growth_->at(*this, pixel_of(x, z));
        if (const auto cell = region_registry::cell_of(id)) {
            const auto [sx, sz] = site_of(*cell);
            const float64 distance =
                measure_edge ? growth_->distance_to_edge(*this, id, x, z) : 0.0;
            return {.cell = *cell, .site_x = sx, .site_z = sz, .edge_distance = distance};
        }
    }
    const float64 f  = params_.warp_frequency;
    const float64 wx = x + (warp_.fractal((x * f) + 11.0, (z * f) + 3.0, 3) * params_.warp_voxels);
    const float64 wz = z + (warp_.fractal((x * f) + 23.0, (z * f) + 41.0, 3) * params_.warp_voxels);

    const vec2i around{
        static_cast<int32>(std::lround(wx / params_.spacing_voxels)),
        static_cast<int32>(std::lround(wz / params_.spacing_voxels)),
    };

    constexpr int32 side = (search_reach * 2) + 1;
    region_sample nearest;
    float64 nearest_sq = std::numeric_limits<float64>::max();
    for (int32 i = 0; i < side * side; ++i) {
        const vec2i cell    = around + vec2i{(i % side) - search_reach, (i / side) - search_reach};
        const auto [sx, sz] = site_of(cell);
        const float64 dx    = wx - sx;
        const float64 dz    = wz - sz;
        const float64 sq    = (dx * dx) + (dz * dz);
        if (sq < nearest_sq) {
            nearest_sq = sq;
            nearest    = {.cell = cell, .site_x = sx, .site_z = sz};
        }
    }

    if (!measure_edge) {
        return nearest;
    }
    nearest.edge_distance = std::numeric_limits<float64>::max();
    for (int32 i = 0; i < side * side; ++i) {
        const vec2i cell = around + vec2i{(i % side) - search_reach, (i / side) - search_reach};
        if (cell == nearest.cell) {
            continue;
        }
        const auto [bx, bz]   = site_of(cell);
        const float64 dx      = bx - nearest.site_x;
        const float64 dz      = bz - nearest.site_z;
        const float64 gap     = std::sqrt((dx * dx) + (dz * dz));
        const float64 to_b    = ((wx - bx) * (wx - bx)) + ((wz - bz) * (wz - bz));
        nearest.edge_distance = std::min(nearest.edge_distance, (to_b - nearest_sq) / (2.0 * gap));
    }
    return nearest;
}

region_registry::region_registry(
    std::optional<int32> region_radius
)
    : region_radius_{region_radius} {}

auto region_registry::id_of(
    vec2i cell
) -> region_id {
    const int32 span = (2 * cell_reach) + 1;
    const int32 x    = std::clamp(cell.x, -cell_reach, cell_reach) + cell_reach;
    const int32 z    = std::clamp(cell.y, -cell_reach, cell_reach) + cell_reach;
    return static_cast<region_id>(1 + x + (z * span));
}

auto region_registry::cell_of(
    region_id id
) -> std::optional<vec2i> {
    if (id == void_region) {
        return std::nullopt;
    }
    const int32 span   = (2 * cell_reach) + 1;
    const int32 packed = static_cast<int32>(id) - 1;
    if (packed >= span * span) {
        return std::nullopt;
    }
    return vec2i{(packed % span) - cell_reach, (packed / span) - cell_reach};
}

auto region_registry::kind_of(
    vec2i cell
) const -> region_kind {
    if (region_radius_ && std::max(std::abs(cell.x), std::abs(cell.y)) > *region_radius_) {
        return region_kind::empty;
    }
    return region_kind::land;
}

auto region_registry::describe(
    region_id id
) const -> region_desc {
    const auto cell = cell_of(id);
    if (!cell) {
        return {};
    }
    return {.kind = kind_of(*cell), .cell = *cell};
}

namespace {

auto field_index(
    int32 x, int32 z
) -> std::size_t {
    return static_cast<std::size_t>((z * region_field::side) + x);
}

}  // namespace

auto region_field::region_at(
    int32 wx, int32 wz
) const -> region_id {
    const int32 x = ::vw::content::tile_floor_div(wx, region_cell_voxels) - first_cell.x;
    const int32 z = ::vw::content::tile_floor_div(wz, region_cell_voxels) - first_cell.y;
    if (x < 0 || z < 0 || x >= side || z >= side) {
        return void_region;
    }
    return ids[field_index(x, z)];
}

auto region_field::raster() const -> region_raster {
    region_raster inner;
    for (int32 z = 0; z < region_raster_side; ++z) {
        for (int32 x = 0; x < region_raster_side; ++x) {
            inner.set(x, z, ids[field_index(x + margin, z + margin)]);
        }
    }
    return inner;
}

region_layout::region_layout(
    region_map::params map, std::optional<int32> region_radius
)
    : map_{map}
    , registry_{region_radius}
    , reach_voxels_{
          region_radius ?
              (static_cast<float64>(*region_radius) + search_reach + 0.5) * map.spacing_voxels +
                  2.0 * std::abs(map.warp_voxels) :
              std::numeric_limits<float64>::max()
      } {}

auto region_layout::region_at(
    float64 x, float64 z
) const -> region_id {
    if (std::max(std::abs(x), std::abs(z)) > reach_voxels_) {
        return void_region;
    }
    const vec2i column{
        ::vw::content::tile_floor_div(
            static_cast<int32>(std::floor(x)), ::vw::content::stored_chunk_side
        ),
        ::vw::content::tile_floor_div(
            static_cast<int32>(std::floor(z)), ::vw::content::stored_chunk_side
        ),
    };
    if (!::vw::content::inside_world_columns(column)) {
        return void_region;
    }
    if (map_.growth_) {
        const auto id = map_.growth_->at(map_, pixel_of(x, z));
        return registry_.describe(id).kind == region_kind::land ? id : void_region;
    }
    const vec2i cell = map_.cell_at(x, z);
    return registry_.kind_of(cell) == region_kind::empty ?
        void_region :
        region_registry::id_of(cell);
}

auto region_layout::cell_region_(
    vec2i raster_cell
) const -> region_id {
    const float64 half = static_cast<float64>(region_cell_voxels) * 0.5;
    return region_at(
        (static_cast<float64>(raster_cell.x) * region_cell_voxels) + half,
        (static_cast<float64>(raster_cell.y) * region_cell_voxels) + half
    );
}

auto region_layout::raster(
    ::vw::content::tile_coord tile
) const -> region_raster {
    region_raster cells;
    if (map_.growth_) {
        map_.growth_->read(
            map_, registry_, tile * region_raster_side, region_raster_side, cells.cells
        );
        return cells;
    }
    for (int32 z = 0; z < region_raster_side; ++z) {
        for (int32 x = 0; x < region_raster_side; ++x) {
            cells.set(
                x,
                z,
                cell_region_({(tile.x * region_raster_side) + x, (tile.y * region_raster_side) + z})
            );
        }
    }
    return cells;
}

auto region_layout::field(
    ::vw::content::tile_coord tile
) const -> region_field {
    constexpr int32 n  = region_field::side;
    constexpr auto all = static_cast<std::size_t>(n * n);
    region_field field;
    field.first_cell = {
        (tile.x * region_raster_side) - region_field::margin,
        (tile.y * region_raster_side) - region_field::margin,
    };
    field.ids.resize(all);
    if (map_.growth_) {
        map_.growth_->read(map_, registry_, field.first_cell, n, field.ids);
        return field;
    }
    for (int32 z = 0; z < n; ++z) {
        for (int32 x = 0; x < n; ++x) {
            field.ids[field_index(x, z)] = cell_region_(field.first_cell + vec2i{x, z});
        }
    }

    return field;
}

}  // namespace vw::game
