module vw.atlas;

import std;
import vw.core;
import vw.world;
import vw.gfx.image;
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
    const auto [x, z]  = point;
    const auto shape   = relief.shape_at(x, z);
    const auto primary = relief.settings().prototype ? relief.get_regions().primary_at(x, z) : id;
    map_sample result{
        .region = id, .primary = primary, .height = shape.surface, .biome = shape.biome
    };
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

auto region_addresses(
    const game::region_layout& layout, std::span<const content::region_id> ids
) -> std::string {
    std::string result;
    for (const auto id : ids) {
        const auto* cell = layout.cell_info(id);
        if (!cell)
            continue;
        if (!result.empty())
            result.push_back(',');
        std::format_to(
            std::back_inserter(result), "{}/{}", cell->address.ring, cell->address.sector
        );
    }
    return result;
}

struct map_builder::cache {
    struct page {
        vec2i first;
        vec2i size;
        bool detailed = false;
        std::vector<map_sample> samples;
    };

    struct tile {
        uint64 last = 0;
        int32 scale = 0;
        vec2i phase{};
        std::optional<content::region_raster> raster;
        std::vector<content::region_id> regions;
        std::optional<std::vector<vec2i>> trees;
        std::vector<page> pages;
    };

    struct region {
        uint64 last = 0;
        std::shared_ptr<const content::region_plan> plan;
        uint32 rejected = 0;
    };

    static constexpr int32 side = content::world_tiles_side;
    std::vector<tile> tiles     = std::vector<tile>(side * side);
    std::vector<region> plans   = std::vector<region>(std::size_t{1} << 16);
    uint64 tick                 = 0;

    auto tile_at(
        vec2i coord
    ) -> tile& {
        return tiles[offset(coord + vec2i{side / 2}, side)];
    }

    auto trim() -> void {
        constexpr std::size_t budget = 64 * 1024 * 1024 / sizeof(map_sample);
        std::size_t samples          = 0;
        std::vector<tile*> older;
        for (auto& entry : tiles) {
            if (!entry.last)
                continue;
            if (tick - entry.last > 12) {
                entry = {};
                continue;
            }
            for (const auto& block : entry.pages)
                samples += block.samples.size();
            if (entry.last != tick)
                older.push_back(&entry);
        }
        if (samples > budget) {
            std::ranges::sort(older, {}, &tile::last);
            for (auto* entry : older) {
                for (const auto& block : entry->pages)
                    samples -= block.samples.size();
                entry->pages.clear();
                if (samples <= budget)
                    break;
            }
        }
        for (auto& entry : plans)
            if (entry.plan && tick - entry.last > 12)
                entry = {};
    }
};

map_builder::map_builder(
    task_executor& executor,
    map_request request,
    game::terrain_params terrain,
    game::world_settings settings,
    bool interactive
)
    : relief_{std::make_shared<const game::relief_noise>(std::move(terrain), settings)}
    , cache_{interactive ? std::make_unique<cache>() : nullptr}
    , levels_{game::overworld_levels(relief_)}
    , flora_{relief_}
    , jobs_{executor, [this](uint32, std::size_t& index) {
                if (!cancelled_.load(std::memory_order_relaxed))
                    run_(index);
            }} {
    if (!restart(request))
        cancelled_ = true;
}

auto map_builder::restart(
    map_request request
) -> bool {
    if (stage_ != stage::complete || !request.valid())
        return false;
    cancelled_ = false;
    map_       = {.request = request, .relief = relief_};
    stage_     = stage::prepare;
    submit_(1);
    return true;
}

auto map_builder::prepare_() -> void {
    if (cache_) {
        ++cache_->tick;
        cache_->trim();
    }
    plans_.clear();
    tiles_.clear();
    auto& request = map_.request;
    if (request.fit_regions) {
        const auto half = relief_->get_regions().extent_voxels();
        const auto side =
            std::min(world_side, (2 * (half + cell_side) + tile_side - 1) / tile_side * tile_side);
        if (side > request.size.x) {
            request.size = vec2i{side};
            if (request.auto_scale || (cache_ && !request.valid()))
                request.scale = (side + 1023) / 1024;
            if (!request.valid()) {
                cancelled_ = true;
                return;
            }
        }
    }
    if (cache_) {
        map_.window_size  = request.size;
        map_.window_scale = request.scale;
        request           = request.window_raster();
    }
    const auto extent = request.pixels();
    map_.samples.resize(static_cast<std::size_t>(extent.x) * extent.y);
    const auto world_tile = [](vec2i point) {
        const auto tile = tile_of(point);
        return vec2i{
            std::clamp(tile.x, content::world_tile_min, content::world_tile_max),
            std::clamp(tile.y, content::world_tile_min, content::world_tile_max)
        };
    };
    const auto first = world_tile(request.corner());
    const auto last  = world_tile(request.corner() + request.size - vec2i{1});
    if (!cache_ && !request.needs_plans() &&
        (request.layer == map_layer::biomes || request.layer == map_layer::height ||
         request.layer == map_layer::materials)) {
        relief_->get_regions().prepare_raster(first, last);
    }
    for (int32 z = first.y; z <= last.y; ++z) {
        for (int32 x = first.x; x <= last.x; ++x)
            tiles_.push_back({.coord = {x, z}});
    }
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
        case stage::prepare:
            prepare_();
            break;
        case stage::terrain:
            if (cache_)
                cached_tile_(tiles_[index]);
            else
                sample_tile_(tiles_[index]);
            break;
        case stage::plans:
            plan_(plans_[index]);
            break;
        case stage::compose:
            compose_();
            break;
        case stage::trees:
            trees_(tiles_[index]);
            break;
        case stage::complete:
            break;
    }
}

auto map_builder::plan_(
    plan_work& work
) -> void {
    const auto id = work.region;
    auto* cached  = cache_ ? &cache_->plans[id] : nullptr;
    if (cached) {
        cached->last = cache_->tick;
        if (cached->plan) {
            work.plan     = cached->plan;
            work.rejected = cached->rejected;
            work.reused   = true;
            return;
        }
    }
    auto made = cache_ || map_.request.statistics ?
        game::overworld_planner{relief_}.plan_with_stats(id, work.rejected) :
        levels_.planner->plan(id);
    work.plan = std::make_shared<const content::region_plan>(std::move(made));
    if (cached) {
        cached->plan     = work.plan;
        cached->rejected = work.rejected;
    }
}

auto map_builder::cached_tile_(
    tile_work& work
) -> void {
    const auto& view  = map_.request;
    auto& tile        = cache_->tile_at(work.coord);
    tile.last         = cache_->tick;
    const auto origin = work.coord * tile_side;
    const auto phase  = view.point(view.pixel_of(origin + vec2i{view.scale - 1})) - origin;
    if (tile.scale != view.scale || tile.phase != phase) {
        tile.pages.clear();
        tile.scale = view.scale;
        tile.phase = phase;
    }
    if (!tile.raster) {
        tile.raster  = levels_.layout->raster_of(work.coord);
        tile.regions = ecs::regions_in(*tile.raster);
    }
    if (view.needs_plans())
        work.regions = tile.regions;
    if (tile.regions.empty())
        return;
    const int32 span   = view.scale == 1 ? 128 : view.scale == 2 ? 256 : tile_side;
    const int32 blocks = tile_side / span;
    if (tile.pages.empty())
        tile.pages.resize(static_cast<std::size_t>(blocks * blocks));
    const auto extent = view.pixels();
    for (int32 bz = 0; bz < blocks; ++bz) {
        for (int32 bx = 0; bx < blocks; ++bx) {
            const auto corner = origin + vec2i{bx, bz} * span;
            const auto first  = view.pixel_of(corner + vec2i{view.scale - 1});
            const auto end    = view.pixel_of(corner + vec2i{span - 1}) + vec2i{1};
            const vec2i low{std::max(first.x, 0), std::max(first.y, 0)};
            const vec2i high{std::min(end.x, extent.x), std::min(end.y, extent.y)};
            if (low.x >= high.x || low.y >= high.y)
                continue;
            auto& block = tile.pages[offset({bx, bz}, blocks)];
            if (block.samples.empty() || (view.detailed() && !block.detailed)) {
                cache::page made{
                    .first = view.point(first), .size = end - first, .detailed = view.detailed()
                };
                made.samples.resize(static_cast<std::size_t>(made.size.x) * made.size.y);
                for (int32 z = 0; z < made.size.y; ++z) {
                    if (cancelled_.load(std::memory_order_relaxed))
                        return;
                    for (int32 x = 0; x < made.size.x; ++x) {
                        const auto point = made.first + vec2i{x, z} * view.scale;
                        const auto local = (point - origin) / cell_side;
                        const auto id    = tile.raster->at(local.x, local.y);
                        made.samples[offset({x, z}, made.size.x)] =
                            sample(*relief_, point, id, view.layer);
                    }
                }
                block = std::move(made);
                ++work.created;
            } else {
                ++work.reused;
            }
            for (int32 z = low.y; z < high.y; ++z) {
                const vec2i row{low.x, z};
                std::copy_n(
                    block.samples.data() + offset(row - first, block.size.x),
                    high.x - low.x,
                    map_.samples.data() + offset(row, extent.x)
                );
            }
        }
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
    const auto low     = map_.request.corner();
    const auto high    = low + map_.request.size;
    const auto visible = [&](vec2i p) {
        return p.x >= low.x && p.x < high.x && p.y >= low.y && p.y < high.y;
    };
    auto* cached = cache_ ? &cache_->tile_at(tile.coord).trees : nullptr;
    if (cached && *cached) {
        std::ranges::copy_if(**cached, std::back_inserter(tile.trees), visible);
        return;
    }
    std::vector<vec2i> roots;
    std::vector<content::ground_patch> cleared;
    for (const auto id : tile.regions) {
        const auto it = std::ranges::lower_bound(plans_, id, {}, &plan_work::region);
        cleared.append_range(it->plan->ground);
    }
    const auto first     = tile.coord * tile_side;
    constexpr int32 step = game::plant_cell_voxels;
    for (int32 z = first.y; z < first.y + tile_side; z += step) {
        if (cancelled_.load(std::memory_order_relaxed))
            return;
        if (!cached && (z + step <= low.y || z >= high.y))
            continue;
        for (int32 x = first.x; x < first.x + tile_side; x += step) {
            if (!cached && (x + step <= low.x || x >= high.x))
                continue;
            const auto root = flora_.tree_root({x / step, z / step}, cleared);
            if (root) {
                const vec2i point{root->x, root->z};
                if (cached)
                    roots.push_back(point);
                if (visible(point))
                    tile.trees.push_back(point);
            }
        }
    }
    if (cached)
        *cached = std::move(roots);
}

auto map_builder::ready() -> bool {
    const auto state = jobs_.get_stats();
    if (state.running || state.queued)
        return false;
    if (cancelled_ || stage_ == stage::complete || stage_ == stage::compose) {
        stage_ = stage::complete;
        return true;
    }
    if (stage_ == stage::prepare) {
        stage_ = stage::terrain;
        submit_(tiles_.size());
        return false;
    }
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
        stage_ = stage::plans;
        submit_(ids.size());
        return false;
    }
    if (stage_ == stage::plans && map_.request.layer == map_layer::vegetation) {
        stage_ = stage::trees;
        submit_(tiles_.size());
        return false;
    }
    stage_ = stage::compose;
    submit_(1);
    return false;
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
    if (cancelled_ && map_.request.fit_regions && !map_.request.valid())
        return std::unexpected("Region overview exceeds 4096 pixels per side. Increase --scale.");
    if (cancelled_)
        return std::unexpected("Invalid map request or executor stopped");
    return std::move(map_);
}

auto map_builder::compose_() -> void {
    const auto low  = map_.request.corner();
    const auto high = low + map_.request.size - vec2i{1};
    auto& stats     = map_.stats;
    if (map_.request.statistics || map_.request.layer == map_layer::rings ||
        map_.request.layer == map_layer::difficulty) {
        for (const auto& cell : relief_->get_regions().cells())
            stats.outer_ring = std::max(stats.outer_ring, cell.address.ring);
    }
    for (const auto& entry : plans_) {
        if (cancelled_.load(std::memory_order_relaxed))
            return;
        if (map_.request.statistics)
            stats.rejected += entry.rejected;
        if (!entry.reused)
            ++stats.new_plans;
        for (const auto& object : entry.plan->objects) {
            const auto& b = object.bounds;
            if (b.low.x > high.x || b.high.x < low.x || b.low.z > high.y || b.high.z < low.y)
                continue;
            map_.objects.push_back(object);
            if (object.kind == game::dungeon_object) {
                const auto layout = game::unpack_dungeon(object);
                if (!layout || layout->floors < 1 || layout->floors > 6)
                    continue;
                dungeon_info info{
                    .seed     = object.seed,
                    .entrance = layout->entrance,
                    .heart    = layout->heart,
                    .centre = {std::midpoint(b.low.x, b.high.x), std::midpoint(b.low.z, b.high.z)},
                    .side   = std::max(b.high.x - b.low.x, b.high.z - b.low.z) + 25,
                    .floors = layout->floors
                };
                for (int32 i = 0; i < info.floors; ++i)
                    info.elevations[i] = layout->floor_y(i);
                for (const auto& room : layout->rooms)
                    ++info.rooms[room.floor];
                map_.dungeons.push_back(info);
            }
        }
    }
    for (const auto& tile : tiles_) {
        map_.trees.append_range(tile.trees);
        stats.new_pages += tile.created;
        stats.reused_pages += tile.reused;
    }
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
    if (cache_ && !cancelled_)
        map_.image = render_map(map_);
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
