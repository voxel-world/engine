module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

namespace {

constexpr int32 chunk_side = ::vw::content::stored_chunk_side;

auto drop_loose_cover(
    terrain_chunk_draft& chunk
) -> void {
    const auto view = chunk.voxels.read();
    std::vector<::vw::content::cover_layer::entry> kept;
    bool loose = false;
    chunk.cover.for_each([&](const auto& entry) {
        const vec3i above = entry.support + vec3i{0, 1, 0};
        const bool holds  = !view.voxel_at(entry.support).is_empty() &&
            (above.y >= chunk_side || view.voxel_at(above).is_empty());
        if (holds) {
            kept.push_back(entry);
        }
        loose = loose || !holds;
    });
    if (loose) {
        chunk.cover = ::vw::content::cover_layer{kept};
    }
}

auto fill_object(
    const object_shape& shape,
    const ::vw::content::plan_box& bounds,
    terrain_column_draft& column,
    int32 units
) -> void {
    const vec2i low  = column.coord * chunk_side;
    const vec2i high = low + vec2i{chunk_side - 1, chunk_side - 1};
    if (bounds.low.x > high.x || bounds.high.x < low.x || bounds.low.z > high.y ||
        bounds.high.z < low.y) {
        return;
    }
    const int32 first = std::max(
        ::vw::content::tile_floor_div(bounds.low.y, chunk_side), ::vw::content::world_chunk_min_y
    );
    const int32 last = std::min(
        ::vw::content::tile_floor_div(bounds.high.y, chunk_side), ::vw::content::world_chunk_max_y
    );
    for (int32 level = first; level <= last; ++level) {
        if (!shape.touches({column.coord.x, level, column.coord.y})) {
            continue;
        }
        if (auto* chunk = column.chunk_at(level, units)) {
            shape.fill(*chunk);
            chunk->voxels.compact_pages();
            drop_loose_cover(*chunk);
        }
    }
}

}  // namespace

auto world_layout::raster_of(
    ::vw::content::tile_coord tile
) const -> ::vw::content::region_raster {
    constexpr int32 side = ::vw::content::region_raster_side;
    ::vw::content::region_raster raster;
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            raster.set(x, z, region_at((tile * side) + vec2i{x, z}));
        }
    }
    return raster;
}

auto object_registry::add(
    std::string kind, std::shared_ptr<const object_builder> builder
) -> void {
    builders_.insert_or_assign(std::move(kind), std::move(builder));
}

auto object_registry::shape_of(
    const ::vw::content::placed_object& object
) const -> std::shared_ptr<const object_shape> {
    const auto found = builders_.find(object.kind);
    return found != builders_.end() ? found->second->shape_of(object) : nullptr;
}

auto prepare_region(
    const object_registry& objects, ::vw::content::region_plan plan
) -> std::shared_ptr<const planned_region> {
    auto ready = std::make_shared<planned_region>();
    ready->shapes.reserve(plan.objects.size());
    for (const auto& object : plan.objects) {
        ready->shapes.push_back(objects.shape_of(object));
    }
    ready->plan = std::make_shared<const ::vw::content::region_plan>(std::move(plan));
    return ready;
}

auto regions_in(
    const ::vw::content::region_raster& raster
) -> std::vector<::vw::content::region_id> {
    std::vector<::vw::content::region_id> found{raster.cells.begin(), raster.cells.end()};
    std::ranges::sort(found);
    const auto repeated = std::ranges::unique(found);
    found.erase(repeated.begin(), repeated.end());
    std::erase(found, ::vw::content::void_region);
    return found;
}

auto assemble_column(
    const tile_builder& tiles, planned_regions regions, vec2i coord, int32 world_units_per_voxel
) -> terrain_column_draft {
    std::vector<std::shared_ptr<const ::vw::content::region_plan>> plans;
    plans.reserve(regions.size());
    for (const auto& region : regions) {
        plans.push_back(region->plan);
    }
    terrain_context context{
        .cx              = coord.x,
        .cz              = coord.y,
        .voxels_per_cell = 1,
        .chunks          = {},
        .solid           = {},
        .plans           = plans
    };
    tiles.build_column(context);
    terrain_column_draft column{
        .coord = coord, .chunks = std::move(context.chunks), .solid = std::move(context.solid)
    };
    for (const auto& region : regions) {
        for (std::size_t at = 0; at < region->shapes.size(); ++at) {
            if (region->shapes[at]) {
                fill_object(
                    *region->shapes[at],
                    region->plan->objects[at].bounds,
                    column,
                    world_units_per_voxel
                );
            }
        }
    }
    return column;
}

}  // namespace vw::ecs
