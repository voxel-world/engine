module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::chunk_of_slot;
using ::vw::content::chunk_slot;
using ::vw::content::encode_chunk;
using ::vw::content::inside_world_height;
using ::vw::content::inside_world_tiles;
using ::vw::content::light_field;
using ::vw::content::model_view;
using ::vw::content::tile_change;
using ::vw::content::tile_chunks;
using ::vw::content::tile_coord;
using ::vw::content::top_map;
using ::vw::content::voxel_occupancy;

namespace {

constexpr log::log_category lc_tiles{"generation_queue"};
constexpr int32 tile_columns = tile_chunks * tile_chunks;

auto pages_all(
    const model_view& view, const auto& test
) -> bool {
    const int32 pages = light_field::pages_side;
    for (int32 z = 0; z < pages; ++z) {
        for (int32 y = 0; y < pages; ++y) {
            for (int32 x = 0; x < pages; ++x) {
                if (!test(view.page_at({x, y, z}))) {
                    return false;
                }
            }
        }
    }
    return true;
}

auto known_open_air(
    const terrain_chunk_draft& chunk
) -> bool {
    if (!chunk.cover.empty() || !chunk.fixtures.empty() || !chunk.metadata.empty()) {
        return false;
    }
    return pages_all(chunk.voxels.read(), [](const auto& page) {
        return page.colors.is_uniform() && page.colors.uniform.is_empty() &&
            page.states.is_uniform() && page.states.uniform == voxel_state{};
    });
}

auto sort_by_height(
    std::vector<terrain_chunk_draft>& chunks
) -> void {
    std::ranges::sort(chunks, {}, [](const terrain_chunk_draft& chunk) { return chunk.coord.y; });
}

auto solid_of(
    const terrain_chunk_draft& chunk
) -> std::optional<voxel> {
    if (!chunk.cover.empty() || !chunk.fixtures.empty() || !chunk.metadata.empty()) {
        return std::nullopt;
    }
    const auto view = chunk.voxels.read();
    std::optional<voxel> found;
    const bool same = pages_all(view, [&](const auto& page) {
        if (!page.colors.is_uniform() || page.colors.uniform.is_empty() ||
            !page.materials.is_uniform() || !page.states.is_uniform() ||
            page.states.uniform != voxel_state{}) {
            return false;
        }
        const voxel value{page.colors.uniform, page.materials.uniform};
        if (!found) {
            found = value;
        }
        return *found == value;
    });
    return same ? found : std::nullopt;
}

auto solid_record(
    voxel value
) -> ::vw::content::encoded_chunk {
    return {
        .kind    = ::vw::content::stored_chunk_kind::uniform,
        .uniform = {.value = value, .state = {}},
        .frame   = {},
    };
}

auto fold_solid(
    terrain_column_draft& column
) -> void {
    std::erase_if(column.chunks, [&](const terrain_chunk_draft& chunk) {
        const auto rock = solid_of(chunk);
        if (rock) {
            column.solid.push_back({.y = chunk.coord.y, .value = *rock});
        }
        return rock.has_value();
    });
    std::ranges::sort(column.solid, {}, &solid_level::y);
}

auto tops_of(
    const terrain_column_draft& column
) -> top_map {
    top_map tops;
    if (!column.solid.empty()) {
        tops.cover_all(column.solid.back().y);
    }
    auto voxels = std::make_unique<voxel_occupancy>();
    for (const auto& chunk : column.chunks | std::views::reverse) {
        const int32 ceiling = ((chunk.coord.y + 1) * voxel_occupancy::side) - 1;
        if (tops.low() >= ceiling) {
            break;
        }
        voxels->clear();
        if (::vw::content::build_x_rows(chunk.voxels.read(), *voxels)) {
            tops.cover(chunk.coord.y, *voxels);
        }
    }
    return tops;
}

auto generation_limit(
    task_executor& jobs
) -> uint32 {
    const uint32 workers = jobs.get_stats().workers;
    return workers > 1 ? workers - 1 : 1;
}

}  // namespace

struct stored_slot {
    uint16 slot = 0;
    ::vw::content::encoded_chunk chunk{};
};

struct generation_queue::tile_build {
    tile_coord tile{};
    std::chrono::steady_clock::time_point started{};
    std::optional<::vw::content::region_raster> raster{};
    std::vector<std::shared_ptr<const planned_region>> regions{};
    std::vector<std::vector<stored_slot>> encoded =
        std::vector<std::vector<stored_slot>>(static_cast<std::size_t>(tile_columns));
    std::vector<std::vector<uint8>> tops =
        std::vector<std::vector<uint8>>(static_cast<std::size_t>(tile_columns));
    std::atomic<int32> remaining{0};
    std::atomic<bool> failed{false};
    std::atomic<uint8> error{0};

    auto fail(
        ::vw::content::store_error reason
    ) -> void {
        error.store(static_cast<uint8>(reason));
        failed.store(true);
    }
};

generation_queue::generation_queue(
    std::shared_ptr<::vw::content::world_store> store,
    generation_levels levels,
    task_executor& jobs,
    int32 world_units_per_voxel
)
    : store_{std::move(store)}
    , levels_{std::move(levels)}
    , executor_{&jobs}
    , units_{world_units_per_voxel}
    , jobs_{jobs, [this](uint32, job& work) { run_(work); }, generation_limit(jobs)} {}

generation_queue::~generation_queue() {
    {
        const std::scoped_lock lock{gate_->mutex};
        gate_->open = false;
    }
    jobs_.close();
    jobs_.wait();
}

auto generation_queue::count_(
    uint64 generation_stats::* field, uint64 amount
) -> void {
    const std::scoped_lock lock{mutex_};
    stats_.*field += amount;
}

auto generation_queue::stats() const -> generation_stats {
    generation_stats copy;
    {
        const std::scoped_lock lock{mutex_};
        copy         = stats_;
        copy.pending = static_cast<uint32>(pending_.size());
    }
    return copy;
}

auto generation_queue::request(
    tile_coord tile
) -> bool {
    {
        const std::scoped_lock lock{mutex_};
        if (!pending_.insert(tile).second) {
            return false;
        }
    }
    submit_({.stage = job_stage::probe, .tile = tile, .build = {}, .index = 0});
    return true;
}

auto generation_queue::submit_(
    job work
) -> void {
    const tile_coord tile = work.tile;
    if (!jobs_.submit(std::move(work))) {
        const std::scoped_lock lock{mutex_};
        pending_.erase(tile);
    }
}

auto generation_queue::wait_idle() -> void {
    jobs_.wait();
}

auto generation_queue::try_pop() -> std::optional<tile_arrival> {
    const std::scoped_lock lock{mutex_};
    if (completed_.empty()) {
        return std::nullopt;
    }
    auto arrival = completed_.front();
    completed_.pop_front();
    pending_.erase(arrival.tile);
    return arrival;
}

auto generation_queue::is_pending(
    tile_coord tile
) const -> bool {
    const std::scoped_lock lock{mutex_};
    return pending_.contains(tile);
}

auto generation_queue::pending_count() const -> uint32 {
    const std::scoped_lock lock{mutex_};
    return static_cast<uint32>(pending_.size());
}

auto generation_queue::finish_(
    tile_arrival arrival
) -> void {
    const std::scoped_lock lock{mutex_};
    completed_.push_back(arrival);
}

auto generation_queue::fail_(
    tile_coord tile, ::vw::content::store_error error
) -> void {
    log::error(
        lc_tiles, "tile {}.{} cannot be stored: {}", tile.x, tile.y, ::vw::content::describe(error)
    );
    count_(&generation_stats::failures);
    finish_({.tile = tile, .known = false, .generated = false, .directory = {}});
}

auto generation_queue::spend_(
    job_stage stage, std::chrono::steady_clock::time_point since
) -> void {
    const float64 spent =
        std::chrono::duration<float64, std::milli>(std::chrono::steady_clock::now() - since)
            .count();
    const std::scoped_lock lock{mutex_};
    stats_.stage_ms[static_cast<std::size_t>(stage)] += spent;
}

auto generation_queue::run_(
    job& work
) -> void {
    const auto started = std::chrono::steady_clock::now();
    switch (work.stage) {
        case job_stage::probe:
            probe_(work.tile);
            break;
        case job_stage::region:
            region_(work.region);
            break;
        case job_stage::column:
            column_(work.build, work.index);
            return;
        case job_stage::encode:
            return;
        case job_stage::seal:
            seal_(*work.build);
            break;
    }
    spend_(work.stage, started);
}

auto generation_queue::probe_(
    tile_coord tile
) -> void {
    if (!inside_world_tiles(tile)) {
        finish_({.tile = tile, .known = true, .generated = false, .directory = {}});
        return;
    }
    if (store_->defer_while_held(tile, [this, gate = gate_, tile] {
            const std::scoped_lock lock{gate->mutex};
            if (gate->open) {
                submit_({.stage = job_stage::probe, .tile = tile, .build = {}, .index = 0});
            }
        })) {
        return;
    }
    auto stored = store_->load_index(tile);
    if (!stored) {
        log::error(
            lc_tiles,
            "tile {}.{} cannot be read: {}",
            tile.x,
            tile.y,
            ::vw::content::describe(stored.error())
        );
        count_(&generation_stats::failures);
        finish_({.tile = tile, .known = false, .generated = false, .directory = {}});
        return;
    }
    if (*stored) {
        count_(&generation_stats::tiles_read);
        finish_(
            {.tile = tile, .known = true, .generated = false, .directory = (*stored)->directory()}
        );
        return;
    }
    if (!levels_.tiles) {
        finish_({.tile = tile, .known = false, .generated = false, .directory = {}});
        return;
    }

    auto build     = std::make_shared<tile_build>();
    build->tile    = tile;
    build->started = std::chrono::steady_clock::now();
    if (levels_.layout) {
        build->raster = levels_.layout->raster_of(tile);
    }
    const bool planned = levels_.layout && levels_.planner;
    const auto needed =
        planned ? regions_in(*build->raster) : std::vector<::vw::content::region_id>{};
    build->remaining.store(static_cast<int32>(needed.size()) + 1);
    for (const auto region : needed) {
        want_region_(region, build);
    }
    if (planned) {
        for (const auto region : levels_.layout->regions_near(tile)) {
            want_region_(region, nullptr);
        }
    }
    arrive_region_(build);
}

auto generation_queue::want_region_(
    ::vw::content::region_id region, const std::shared_ptr<tile_build>& build
) -> void {
    bool start = false;
    bool ready = false;
    {
        const std::scoped_lock lock{regions_mutex_};
        const auto [found, fresh] = regions_.try_emplace(region);
        auto& slot                = found->second;
        slot.used                 = ++region_clock_;
        start                     = fresh;
        ready                     = slot.ready != nullptr;
        if (build && ready) {
            build->regions.push_back(slot.ready);
        } else if (build) {
            slot.waiting.push_back(build);
        }
        if (fresh) {
            trim_regions_();
        }
    }
    if (start) {
        submit_({.stage = job_stage::region, .region = region});
    }
    if (build && ready) {
        arrive_region_(build);
    }
}

auto generation_queue::trim_regions_() -> void {
    while (regions_.size() > kept_regions) {
        auto oldest = regions_.end();
        for (auto it = regions_.begin(); it != regions_.end(); ++it) {
            if (it->second.ready &&
                (oldest == regions_.end() || it->second.used < oldest->second.used)) {
                oldest = it;
            }
        }
        if (oldest == regions_.end()) {
            return;
        }
        regions_.erase(oldest);
    }
}

auto generation_queue::plan_of_(
    ::vw::content::region_id region
) -> std::expected<::vw::content::region_plan, ::vw::content::store_error> {
    auto stored = store_->load_plan(region);
    if (stored && *stored) {
        count_(&generation_stats::regions_read);
        return std::move(**stored);
    }
    if (!stored && stored.error() != ::vw::content::store_error::malformed) {
        return std::unexpected(stored.error());
    }
    if (!stored) {
        log::warn(lc_tiles, "plan of region {} is damaged and is planned again", region);
    }
    auto plan   = levels_.planner->plan(region);
    plan.region = region;
    if (auto saved = store_->save_plan(plan); !saved) {
        return std::unexpected(saved.error());
    }
    count_(&generation_stats::regions_planned);
    return plan;
}

auto generation_queue::region_(
    ::vw::content::region_id region
) -> void {
    auto plan = plan_of_(region);
    std::shared_ptr<const planned_region> ready;
    if (plan) {
        ready = prepare_region(levels_.objects, std::move(*plan));
    } else {
        log::error(
            lc_tiles,
            "plan of region {} is unavailable: {}",
            region,
            ::vw::content::describe(plan.error())
        );
    }
    std::vector<std::shared_ptr<tile_build>> waiting;
    {
        const std::scoped_lock lock{regions_mutex_};
        auto& slot = regions_[region];
        waiting    = std::move(slot.waiting);
        if (ready) {
            slot.ready = ready;
            for (const auto& build : waiting) {
                build->regions.push_back(ready);
            }
        } else {
            regions_.erase(region);
        }
    }
    for (const auto& build : waiting) {
        if (!ready) {
            build->fail(plan.error());
        }
        arrive_region_(build);
    }
}

auto generation_queue::arrive_region_(
    const std::shared_ptr<tile_build>& build
) -> void {
    if (build->remaining.fetch_sub(1) != 1) {
        return;
    }
    if (build->failed.load()) {
        fail_(build->tile, static_cast<::vw::content::store_error>(build->error.load()));
        return;
    }
    std::ranges::sort(build->regions, {}, [](const auto& region) { return region->plan->region; });
    build->remaining.store(tile_columns);
    for (int32 index = 0; index < tile_columns; ++index) {
        submit_({.stage = job_stage::column, .tile = build->tile, .build = build, .index = index});
    }
}

auto generation_queue::column_(
    const std::shared_ptr<tile_build>& build, int32 index
) -> void {
    const auto started = std::chrono::steady_clock::now();
    const vec2i coord =
        (build->tile * tile_chunks) + vec2i{index % tile_chunks, index / tile_chunks};
    auto column = run_generator_(*build, coord);
    spend_(job_stage::column, started);

    const auto encoding = std::chrono::steady_clock::now();
    if (!build->failed.load() && !column.empty()) {
        encode_(*build, index, std::move(column));
    }
    spend_(job_stage::encode, encoding);
    if (build->remaining.fetch_sub(1) == 1) {
        submit_({.stage = job_stage::seal, .tile = build->tile, .build = build, .index = 0});
    }
}

auto generation_queue::encode_(
    tile_build& build, int32 index, terrain_column_draft column
) -> void {
    auto& slots = build.encoded[static_cast<std::size_t>(index)];
    for (const auto& level : column.solid) {
        if (const auto slot = chunk_slot({column.coord.x, level.y, column.coord.y})) {
            slots.push_back({.slot = *slot, .chunk = solid_record(level.value)});
        }
    }
    for (const auto& chunk : column.chunks) {
        const auto slot = chunk_slot(chunk.coord);
        if (!slot || known_open_air(chunk)) {
            continue;
        }
        const auto sections = chunk.metadata.sections();
        auto encoded        = encode_chunk({
                   .voxels         = chunk.voxels.read(),
                   .cover          = &chunk.cover,
                   .fixtures       = chunk.fixtures,
                   .other_sections = sections,
        });
        if (!encoded) {
            build.fail(encoded.error());
            return;
        }
        slots.push_back({.slot = *slot, .chunk = std::move(*encoded)});
    }
    if (auto tops = ::vw::content::encode_top_map(tops_of(column))) {
        build.tops[static_cast<std::size_t>(index)] = std::move(*tops);
    } else {
        build.fail(tops.error());
    }
}

auto generation_queue::seal_(
    tile_build& build
) -> void {
    const tile_coord tile = build.tile;
    if (build.failed.load()) {
        fail_(tile, static_cast<::vw::content::store_error>(build.error.load()));
        return;
    }
    tile_change change;
    for (auto& column : build.encoded) {
        for (auto& stored : column) {
            change.put(stored.slot, std::move(stored.chunk));
        }
    }
    for (int32 index = 0; index < tile_columns; ++index) {
        auto& tops = build.tops[static_cast<std::size_t>(index)];
        if (!tops.empty()) {
            change.put_tops(index % tile_chunks, index / tile_chunks, std::move(tops));
        }
    }
    change.set_regions(build.raster);
    build.encoded.clear();

    auto written = store_->update_tile(tile, change);
    if (!written) {
        fail_(tile, written.error());
        return;
    }

    const auto elapsed =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - build.started)
            .count();
    {
        const std::scoped_lock lock{mutex_};
        ++stats_.tiles_generated;
        stats_.last_tile_ms = elapsed;
        stats_.max_tile_ms  = std::max(stats_.max_tile_ms, elapsed);
    }
    finish_({.tile = tile, .known = true, .generated = true, .directory = (*written)->directory()});
}

auto generation_queue::run_generator_(
    const tile_build& build, vec2i coord
) -> terrain_column_draft {
    const auto started = std::chrono::steady_clock::now();
    auto column        = assemble_column(*levels_.tiles, build.regions, coord, units_);
    const auto spent =
        std::chrono::duration<float64, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    const uint64 made = column.chunks.size();
    auto dropped      = std::erase_if(column.chunks, [](const terrain_chunk_draft& chunk) {
        return !inside_world_height(chunk.coord.y);
    });
    dropped += std::erase_if(column.solid, [](const solid_level& level) {
        return !inside_world_height(level.y);
    });
    {
        const std::scoped_lock lock{mutex_};
        stats_.generator_ms += spent;
        stats_.generated_chunks += made;
        stats_.dropped_chunks += dropped;
        ++stats_.columns_generated;
    }
    fold_solid(column);
    sort_by_height(column.chunks);
    return column;
}

}  // namespace vw::ecs
