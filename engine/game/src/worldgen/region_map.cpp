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

}  // namespace

struct region_map::growth_grid {
    params settings;
    std::optional<int32> radius;
    mutable std::once_flag once;
    mutable region_partition partition;
    mutable std::once_flag prepared;
    mutable std::atomic<bool> local_ready = false;
    mutable region_window window{};
    mutable region_partition local;

    growth_grid(
        const params& source, std::optional<int32> limit
    )
        : settings{source}, radius{limit} {}

    auto get() const -> const region_partition& {
        std::call_once(once, [this] { partition = build_region_partition(settings, radius); });
        return partition;
    }

    auto prepare(
        region_window area
    ) const -> void {
        std::call_once(prepared, [this, area] {
            local  = build_region_partition(settings, radius, area);
            window = area;
            local_ready.store(true, std::memory_order_release);
        });
    }

    auto covering(
        vec2i first, int32 width = 1
    ) const -> const region_partition& {
        if (local_ready.load(std::memory_order_acquire) && first.x >= window.first.x &&
            first.y >= window.first.y && first.x + width - 1 <= window.last.x &&
            first.y + width - 1 <= window.last.y)
            return local;
        return get();
    }

    auto read(
        vec2i first, int32 width, std::span<region_id> output
    ) const -> void {
        const auto& data = covering(first, width);
        for (int32 z = 0; z < width; ++z) {
            for (int32 x = 0; x < width; ++x)
                output[z * width + x] = data.owner(first + vec2i{x, z});
        }
    }

    auto distance_to_edge(
        region_id id, float64 x, float64 z
    ) const -> float64 {
        const auto& data   = get();
        const vec2i centre = pixel_of(x, z);
        float64 closest    = std::numeric_limits<float64>::max();
        const auto inspect = [&](int32 dx, int32 dz) {
            const vec2i pixel = centre + vec2i{dx, dz};
            if (data.owner(pixel) == id)
                return;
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
            if (closest <= reach * reach)
                return std::sqrt(closest);
        }
    }
};

region_map::region_map(
    params p, std::optional<int32> radius
)
    : params_{p}, warp_{p.seed ^ 0x5bd1e995U} {
    if (params_.prototype) {
        params_.spacing_voxels =
            std::clamp(std::isfinite(p.spacing_voxels) ? p.spacing_voxels : 256.0, 256.0, 4096.0);
        growth_ = std::make_shared<const growth_grid>(params_, radius);
    }
}

auto region_map::site_of(
    vec2i cell
) const -> std::pair<float64, float64> {
    if (growth_) {
        const auto centre = anchor_of(cell);
        return {centre.x, centre.y};
    }
    const float64 spread = is_home(cell) ? 0.0 : params_.jitter * 2.0;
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
    if (growth_) {
        const auto* entry = growth_->get().cell_info(region_registry::id_of(cell));
        return entry ? entry->centre : vec2i{};
    }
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
        const auto id = growth_->get().owner(pixel_of(x, z));
        if (const auto cell = region_registry::cell_of(id)) {
            const auto [sx, sz]    = site_of(*cell);
            const float64 distance = measure_edge ? growth_->distance_to_edge(id, x, z) : 0.0;
            return {.cell = *cell, .site_x = sx, .site_z = sz, .edge_distance = distance};
        }
        return {.cell = region_registry::empty_cell};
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

region_registry::region_registry(
    std::optional<int32> radius, const region_map& map
)
    : region_radius_{radius}, growth_{map.growth_} {}

auto region_registry::id_of(
    vec2i cell
) -> region_id {
    if (cell == empty_cell)
        return void_region;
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
    if (cell == empty_cell)
        return region_kind::empty;
    if (growth_)
        return growth_->get().info(id_of(cell)) ? region_kind::land : region_kind::empty;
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
    : map_{map, region_radius}
    , registry_{region_radius, map_}
    , reach_voxels_{
          region_radius ?
              (static_cast<float64>(*region_radius) + search_reach + 0.5) * map.spacing_voxels +
                  2.0 * std::abs(map.warp_voxels) :
              std::numeric_limits<float64>::max()
      } {}

auto region_layout::prepare_raster(
    ::vw::content::tile_coord first, ::vw::content::tile_coord last
) const -> void {
    if (!map_.growth_ || map_.growth_->radius.has_value())
        return;
    if (!::vw::content::inside_world_tiles(first) || !::vw::content::inside_world_tiles(last) ||
        first.x > last.x || first.y > last.y)
        return;
    const auto span    = (last - first + vec2i{1}) * region_raster_side;
    const auto padding = 8.0 * map_.get_params().spacing_voxels / region_cell_voxels;
    if (std::max(span.x, span.y) * 0.5 + region_field::margin + padding >= world_half * 0.8)
        return;
    map_.growth_->prepare(
        {first * region_raster_side - vec2i{region_field::margin},
         (last + vec2i{1}) * region_raster_side + vec2i{region_field::margin - 1}}
    );
}

auto region_layout::extent_voxels() const -> int32 {
    if (!map_.growth_ || !map_.growth_->radius)
        return world_half * region_cell_voxels;
    return map_.growth_->get().extent * region_cell_voxels;
}

auto region_layout::cell_info(
    region_address address
) const -> const region_cell* {
    const auto list = cells();
    const auto it   = std::ranges::lower_bound(list, address, {}, &region_cell::address);
    return it != list.end() && it->address == address ? &*it : nullptr;
}

auto region_layout::cells() const -> std::span<const region_cell> {
    if (!map_.growth_)
        return {};
    return map_.growth_->get().cells;
}

auto region_layout::regions() const -> std::span<const region_info> {
    if (!map_.growth_)
        return {};
    return map_.growth_->get().regions;
}

auto region_layout::cell_info(
    region_id id
) const -> const region_cell* {
    return map_.growth_ ? map_.growth_->get().cell_info(id) : nullptr;
}

auto region_layout::info(
    region_id id
) const -> const region_info* {
    return map_.growth_ ? map_.growth_->get().info(id) : nullptr;
}

auto region_layout::primary_at(
    int32 wx, int32 wz
) const -> region_id {
    if (!map_.growth_)
        return region_at(wx, wz);
    const auto pixel = pixel_of(wx, wz);
    return map_.growth_->covering(pixel).primary(pixel);
}

auto region_layout::region_at(
    float64 x, float64 z
) const -> region_id {
    if (map_.growth_) {
        constexpr float64 limit = world_half * region_cell_voxels;
        if (x < -limit || x >= limit || z < -limit || z >= limit)
            return void_region;
        const auto pixel = pixel_of(x, z);
        return map_.growth_->covering(pixel).owner(pixel);
    }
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
    if (map_.growth_) {
        map_.growth_->read(tile * region_raster_side, region_raster_side, cells.cells);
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
        map_.growth_->read(field.first_cell, n, field.ids);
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
