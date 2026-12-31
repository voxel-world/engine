module vw.atlas;

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.game.worldgen;

namespace vw::atlas {

namespace {

constexpr int32 tile_side = content::tile_side_voxels;
constexpr int32 cell_side = content::region_cell_voxels;

auto tile_of(
    vec2i point
) -> vec2i {
    return {
        content::tile_floor_div(point.x, tile_side), content::tile_floor_div(point.y, tile_side)
    };
}

auto offset(
    vec2i point, int32 width
) -> std::size_t {
    return static_cast<std::size_t>(point.y * width + point.x);
}

auto sample(
    const game::relief_noise& relief, vec2i point, content::region_id id, map_layer layer
) -> map_sample {
    if (id == content::void_region)
        return {};
    const auto [x, z] = point;
    const auto shape  = relief.shape_at(x, z);
    map_sample result{.region = id, .height = shape.surface, .biome = shape.biome};
    if (layer == map_layer::materials || layer == map_layer::vegetation) {
        const auto slope = game::relief_noise::slope_between(
            relief.shape_at(x - 1, z).height,
            shape.height,
            relief.shape_at(x + 1, z).height,
            relief.shape_at(x, z - 1).height,
            relief.shape_at(x, z + 1).height
        );
        const auto paint = relief.paint_at(x, z, shape, slope);
        result.surface   = relief.color_at(shape.surface, shape.surface, paint);
        result.cover     = paint.cover;
    }
    return result;
}

}  // namespace

auto sample_at(
    const game::relief_noise& relief, vec2i point, map_layer layer
) -> map_sample {
    const auto tile = tile_of(point);
    if (!content::inside_world_tiles(tile))
        return {};
    return sample(relief, point, relief.region_field_of(tile)->region_at(point.x, point.y), layer);
}

auto map_snapshot::at(
    vec2i pixel
) const -> const map_sample& {
    return samples[offset(pixel, request.pixels().x)];
}

map_builder::map_builder(
    task_executor& executor,
    map_request request,
    game::terrain_params terrain,
    game::world_settings settings
)
    : map_{.request = request, .relief = std::make_shared<const game::relief_noise>(std::move(terrain), settings)}
    , levels_{game::overworld_levels(map_.relief)}
    , flora_{map_.relief}
    , jobs_{executor, [this](uint32, std::size_t& index) {
                if (!cancelled_.load(std::memory_order_relaxed))
                    run_(index);
            }} {
    if (!request.valid()) {
        cancelled_ = true;
        return;
    }
    const auto extent = request.pixels();
    map_.samples.resize(static_cast<std::size_t>(extent.x) * extent.y);
    const auto first = tile_of(request.corner());
    const auto last  = tile_of(request.corner() + request.size - vec2i{1});
    for (int32 z = first.y; z <= last.y; ++z) {
        for (int32 x = first.x; x <= last.x; ++x) {
            if (content::inside_world_tiles({x, z}))
                tiles_.push_back({.coord = {x, z}});
        }
    }
    submit_(tiles_.size());
}

map_builder::~map_builder() {
    cancel();
    jobs_.close();
}

auto map_builder::cancel() -> void {
    cancelled_ = true;
}

auto map_builder::submit_(
    std::size_t count
) -> void {
    for (std::size_t index = 0; index < count; ++index) {
        if (!jobs_.submit(index)) {
            cancelled_ = true;
            return;
        }
    }
}

auto map_builder::run_(
    std::size_t index
) -> void {
    switch (stage_) {
        case stage::terrain:
            sample_tile_(tiles_[index]);
            break;
        case stage::plans: {
            const auto id = plans_[index].region;
            plans_[index] = map_.request.statistics ?
                game::overworld_planner{map_.relief}.plan_with_stats(id, rejected_[index]) :
                levels_.planner->plan(id);
            break;
        }
        case stage::trees:
            trees_(tiles_[index]);
            break;
        case stage::complete:
            break;
    }
}

auto map_builder::sample_tile_(
    tile_work& tile
) -> void {
    const auto& view  = map_.request;
    const auto raster = levels_.layout->raster_of(tile.coord);
    if (view.needs_plans())
        tile.regions = ecs::regions_in(raster);
    const auto origin = tile.coord * tile_side;
    const auto start  = view.pixel_of(origin + vec2i{view.scale - 1});
    const auto end    = view.pixel_of(origin + vec2i{tile_side - 1});
    const auto size   = view.pixels();
    for (int32 z = std::max(start.y, 0); z <= std::min(end.y, size.y - 1); ++z) {
        if (cancelled_.load(std::memory_order_relaxed))
            return;
        for (int32 x = std::max(start.x, 0); x <= std::min(end.x, size.x - 1); ++x) {
            const auto at    = view.point({x, z});
            const auto local = at - origin;
            const auto id    = raster.at(local.x / cell_side, local.y / cell_side);
            if (id != content::void_region) {
                map_.samples[offset({x, z}, size.x)] = sample(*map_.relief, at, id, view.layer);
            }
        }
    }
}

auto map_builder::trees_(
    tile_work& tile
) -> void {
    if (tile.regions.empty() || !map_.relief->params().plants)
        return;
    std::vector<content::ground_patch> cleared;
    for (const auto id : tile.regions) {
        const auto it = std::ranges::lower_bound(plans_, id, {}, &content::region_plan::region);
        cleared.append_range(it->ground);
    }
    const auto low       = map_.request.corner();
    const auto high      = low + map_.request.size;
    const auto first     = tile.coord * tile_side;
    constexpr int32 step = game::plant_cell_voxels;
    for (int32 z = first.y; z < first.y + tile_side; z += step) {
        if (cancelled_.load(std::memory_order_relaxed))
            return;
        if (z + step <= low.y || z >= high.y)
            continue;
        for (int32 x = first.x; x < first.x + tile_side; x += step) {
            if (x + step <= low.x || x >= high.x)
                continue;
            const auto root = flora_.tree_root({x / step, z / step}, cleared);
            if (root && root->x >= low.x && root->x < high.x && root->z >= low.y &&
                root->z < high.y) {
                tile.trees.push_back({root->x, root->z});
            }
        }
    }
}

auto map_builder::ready() -> bool {
    const auto state = jobs_.get_stats();
    if (state.running || state.queued)
        return false;
    if (cancelled_ || stage_ == stage::complete)
        return true;
    if (stage_ == stage::terrain && map_.request.needs_plans()) {
        std::vector<content::region_id> ids;
        for (const auto& tile : tiles_)
            ids.append_range(tile.regions);
        std::ranges::sort(ids);
        const auto unique = std::ranges::unique(ids);
        ids.erase(unique.begin(), unique.end());
        plans_.reserve(ids.size());
        for (const auto id : ids)
            plans_.push_back({.region = id});
        rejected_.resize(ids.size());
        stage_ = stage::plans;
        submit_(ids.size());
        return false;
    }
    if (stage_ == stage::plans && map_.request.layer == map_layer::vegetation) {
        stage_ = stage::trees;
        submit_(tiles_.size());
        return false;
    }
    stage_ = stage::complete;
    return true;
}

auto measure_objects(
    std::span<const content::placed_object> objects, map_statistics& stats
) -> void {
    stats.counts.clear();
    stats.overlaps      = 0;
    stats.intersections = 0;
    std::vector<const content::plan_box*> boxes;
    boxes.reserve(objects.size());
    for (const auto& obj : objects) {
        ++stats.counts[obj.kind];
        boxes.push_back(&obj.bounds);
    }
    std::ranges::sort(boxes, {}, [](const auto* box) { return box->low.x; });
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& a = *boxes[i];
        for (std::size_t j = i + 1; j < boxes.size() && boxes[j]->low.x <= a.high.x; ++j) {
            const auto& b = *boxes[j];
            if (b.low.z > a.high.z || b.high.z < a.low.z)
                continue;
            ++stats.overlaps;
            if (a.meets(b.low, b.high))
                ++stats.intersections;
        }
    }
}

auto map_builder::finish() -> std::expected<map_snapshot, std::string> {
    while (!ready())
        jobs_.wait();
    if (cancelled_)
        return std::unexpected("Invalid map request or executor stopped");
    const auto low  = map_.request.corner();
    const auto high = low + map_.request.size - vec2i{1};
    for (auto& plan : plans_) {
        for (auto& object : plan.objects) {
            const auto& b = object.bounds;
            if (b.low.x > high.x || b.high.x < low.x || b.low.z > high.y || b.high.z < low.y)
                continue;
            map_.objects.push_back(std::move(object));
        }
    }
    for (const auto& tile : tiles_)
        map_.trees.append_range(tile.trees);
    auto& stats     = map_.stats;
    stats.rejected  = std::accumulate(rejected_.begin(), rejected_.end(), uint32{0});
    const auto span = [](int32 a, int32 b) {
        return std::min(b + 1, world_side / 2) - std::max(a, -world_side / 2);
    };
    stats.area_tiles =
        static_cast<float64>(span(low.x, high.x)) * span(low.y, high.y) / (tile_side * tile_side);
    stats.biomes.resize(map_.relief->biomes().size());
    for (const auto& pixel : map_.samples) {
        if (pixel.region == content::void_region)
            continue;
        ++stats.biomes[pixel.biome];
        ++stats.land;
    }
    measure_objects(map_.objects, stats);
    return std::move(map_);
}

auto build_map(
    task_executor& executor,
    map_request request,
    game::terrain_params terrain,
    game::world_settings settings
) -> std::expected<map_snapshot, std::string> {
    return map_builder{executor, request, std::move(terrain), settings}.finish();
}

}  // namespace vw::atlas
