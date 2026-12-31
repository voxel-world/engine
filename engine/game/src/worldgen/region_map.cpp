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

    return field;
}

}  // namespace vw::game
