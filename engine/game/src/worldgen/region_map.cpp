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

}  // namespace

region_map::region_map(
    params p
)
    : params_{p}, warp_{p.seed ^ 0x5bd1e995U} {}

auto region_map::site_of(
    vec2i cell
) const -> std::pair<float64, float64> {
    const float64 spread = is_home(cell) ? 0.0 : params_.jitter * 2.0;
    const float64 ox     = (cell_hash(cell, params_.seed, 1) - 0.5) * spread;
    const float64 oz     = (cell_hash(cell, params_.seed, 2) - 0.5) * spread;
    return {
        (static_cast<float64>(cell.x) + ox) * params_.spacing_voxels,
        (static_cast<float64>(cell.y) + oz) * params_.spacing_voxels,
    };
}

auto region_map::sample(
    float64 x, float64 z
) const -> region_sample {
    const float64 f  = params_.warp_frequency;
    const float64 wx = x + (warp_.fractal((x * f) + 11.0, (z * f) + 3.0, 3) * params_.warp_voxels);
    const float64 wz = z + (warp_.fractal((x * f) + 23.0, (z * f) + 41.0, 3) * params_.warp_voxels);

    const vec2i around{
        static_cast<int32>(std::lround(wx / params_.spacing_voxels)),
        static_cast<int32>(std::lround(wz / params_.spacing_voxels)),
    };

    constexpr int32 side  = (search_reach * 2) + 1;
    constexpr int32 count = side * side;

    std::array<vec2i, count> cells{};
    std::array<std::pair<float64, float64>, count> sites{};

    int32 nearest      = 0;
    float64 nearest_sq = std::numeric_limits<float64>::max();

    for (int32 i = 0; i < count; ++i) {
        cells[i] = around + vec2i{(i % side) - search_reach, (i / side) - search_reach};
        sites[i] = site_of(cells[i]);

        const float64 dx = wx - sites[i].first;
        const float64 dz = wz - sites[i].second;
        const float64 sq = (dx * dx) + (dz * dz);
        if (sq < nearest_sq) {
            nearest_sq = sq;
            nearest    = i;
        }
    }

    const auto [ax, az] = sites[nearest];

    float64 edge = std::numeric_limits<float64>::max();
    for (int32 i = 0; i < count; ++i) {
        if (i == nearest) {
            continue;
        }
        const auto [bx, bz] = sites[i];
        const float64 gap   = std::sqrt(((bx - ax) * (bx - ax)) + ((bz - az) * (bz - az)));
        const float64 to_b  = ((wx - bx) * (wx - bx)) + ((wz - bz) * (wz - bz));
        edge                = std::min(edge, (to_b - nearest_sq) / (2.0 * gap));
    }

    return region_sample{
        .cell          = cells[nearest],
        .site_x        = ax,
        .site_z        = az,
        .edge_distance = edge,
    };
}

region_registry::region_registry(
    region_rule rule
)
    : rule_{rule} {}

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
    switch (rule_) {
        case region_rule::seamless_land:
            return region_kind::land;
        case region_rule::home_island:
            return region_map::is_home(cell) ? region_kind::island : region_kind::empty;
    }
    return region_kind::empty;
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

auto chamfer(
    std::vector<float32>& distance
) -> void {
    constexpr int32 n          = region_field::side;
    constexpr float32 step     = 1.0F;
    constexpr float32 diagonal = 1.41421356F;
    const auto relax           = [&](int32 x, int32 z, int32 dx, int32 dz, float32 cost) {
        const int32 nx = x + dx;
        const int32 nz = z + dz;
        if (nx < 0 || nz < 0 || nx >= n || nz >= n) {
            return;
        }
        auto& here = distance[field_index(x, z)];
        here       = std::min(here, distance[field_index(nx, nz)] + cost);
    };
    for (int32 z = 0; z < n; ++z) {
        for (int32 x = 0; x < n; ++x) {
            relax(x, z, -1, 0, step);
            relax(x, z, 0, -1, step);
            relax(x, z, -1, -1, diagonal);
            relax(x, z, 1, -1, diagonal);
        }
    }
    for (int32 z = n - 1; z >= 0; --z) {
        for (int32 x = n - 1; x >= 0; --x) {
            relax(x, z, 1, 0, step);
            relax(x, z, 0, 1, step);
            relax(x, z, 1, 1, diagonal);
            relax(x, z, -1, 1, diagonal);
        }
    }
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

auto region_field::edge_distance(
    float64 x, float64 z
) const -> float64 {
    const float64 cell = static_cast<float64>(region_cell_voxels);
    const float64 fx   = (x / cell) - 0.5 - static_cast<float64>(first_cell.x);
    const float64 fz   = (z / cell) - 0.5 - static_cast<float64>(first_cell.y);
    const int32 x0     = std::clamp(static_cast<int32>(std::floor(fx)), 0, side - 2);
    const int32 z0     = std::clamp(static_cast<int32>(std::floor(fz)), 0, side - 2);
    const float64 tx   = std::clamp(fx - static_cast<float64>(x0), 0.0, 1.0);
    const float64 tz   = std::clamp(fz - static_cast<float64>(z0), 0.0, 1.0);
    const auto at      = [&](int32 dx, int32 dz) -> float64 {
        return static_cast<float64>(signed_voxels[field_index(x0 + dx, z0 + dz)]);
    };
    const float64 low  = (at(0, 0) * (1.0 - tx)) + (at(1, 0) * tx);
    const float64 high = (at(0, 1) * (1.0 - tx)) + (at(1, 1) * tx);
    return (low * (1.0 - tz)) + (high * tz);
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
    region_map::params map, region_rule rule
)
    : map_{map}, registry_{rule} {}

auto region_layout::region_at(
    float64 x, float64 z
) const -> region_id {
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
    const vec2i cell = map_.sample(x, z).cell;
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
    for (int32 z = 0; z < n; ++z) {
        for (int32 x = 0; x < n; ++x) {
            field.ids[field_index(x, z)] = cell_region_(field.first_cell + vec2i{x, z});
        }
    }

    constexpr float32 far = static_cast<float32>(n * 2);
    std::vector<float32> to_empty(all, far);
    std::vector<float32> to_ground(all, far);
    for (std::size_t i = 0; i < all; ++i) {
        (field.ids[i] == void_region ? to_empty : to_ground)[i] = 0.0F;
    }
    chamfer(to_empty);
    chamfer(to_ground);

    const auto half = static_cast<float32>(region_cell_voxels) * 0.5F;
    field.signed_voxels.resize(all);
    for (std::size_t i = 0; i < all; ++i) {
        const float32 voxels = field.ids[i] == void_region ?
            -((to_ground[i] * static_cast<float32>(region_cell_voxels)) - half) :
            (to_empty[i] * static_cast<float32>(region_cell_voxels)) - half;
        field.signed_voxels[i] =
            std::clamp(voxels, -region_field::reach_voxels, region_field::reach_voxels);
    }
    return field;
}

}  // namespace vw::game
