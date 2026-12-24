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
using ::vw::content::tile_chunks;
using ::vw::content::tile_coord;
using ::vw::content::tile_change;
using ::vw::content::top_map;
using ::vw::content::voxel_occupancy;

namespace {

constexpr log::log_category lc_tiles{"tile_generator"};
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
    if (!chunk.cover.empty() || !chunk.fixtures.empty()) {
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
    if (!chunk.cover.empty() || !chunk.fixtures.empty()) {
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

struct tile_generator::tile_build {
    tile_coord tile{};
    std::chrono::steady_clock::time_point started{};
    std::vector<terrain_column_draft> columns =
        std::vector<terrain_column_draft>(static_cast<std::size_t>(tile_columns));
    std::vector<std::vector<stored_slot>> encoded =
        std::vector<std::vector<stored_slot>>(static_cast<std::size_t>(tile_columns));
    std::vector<std::vector<uint8>> tops =
        std::vector<std::vector<uint8>>(static_cast<std::size_t>(tile_columns));
    std::atomic<int32> remaining{0};
    std::atomic<bool> failed{false};
    std::atomic<uint8> error{0};
};

tile_generator::tile_generator(
    std::shared_ptr<::vw::content::world_store> store,
    std::unique_ptr<terrain_generator> generator,
    task_executor& jobs,
    int32 world_units_per_voxel
)
    : store_{std::move(store)}
    , generator_{std::move(generator)}
    , executor_{&jobs}
    , units_{world_units_per_voxel}
    , jobs_{jobs, [this](uint32, job& work) { run_(work); }, generation_limit(jobs)} {}

tile_generator::~tile_generator() {
    jobs_.close();
    jobs_.wait();
}

auto tile_generator::set_decorator(
    std::shared_ptr<tile_decorator> decorator
) -> void {
    decorator_ = std::move(decorator);
}

auto tile_generator::count_(
    uint64 tile_generator_stats::* field, uint64 amount
) -> void {
    const std::scoped_lock lock{mutex_};
    stats_.*field += amount;
}

auto tile_generator::stats() const -> tile_generator_stats {
    tile_generator_stats copy;
    {
        const std::scoped_lock lock{mutex_};
        copy         = stats_;
        copy.pending = static_cast<uint32>(pending_.size());
    }
    return copy;
}

auto tile_generator::request(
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

auto tile_generator::submit_(
    job work
) -> void {
    const tile_coord tile = work.tile;
    if (!jobs_.submit(std::move(work))) {
        const std::scoped_lock lock{mutex_};
        pending_.erase(tile);
    }
}

auto tile_generator::wait_idle() -> void {
    jobs_.wait();
}

auto tile_generator::try_pop() -> std::optional<tile_arrival> {
    const std::scoped_lock lock{mutex_};
    if (completed_.empty()) {
        return std::nullopt;
    }
    auto arrival = completed_.front();
    completed_.pop_front();
    pending_.erase(arrival.tile);
    return arrival;
}

auto tile_generator::is_pending(
    tile_coord tile
) const -> bool {
    const std::scoped_lock lock{mutex_};
    return pending_.contains(tile);
}

auto tile_generator::pending_count() const -> uint32 {
    const std::scoped_lock lock{mutex_};
    return static_cast<uint32>(pending_.size());
}

auto tile_generator::finish_(
    tile_arrival arrival
) -> void {
    const std::scoped_lock lock{mutex_};
    completed_.push_back(arrival);
}

auto tile_generator::fail_(
    tile_coord tile, ::vw::content::store_error error
) -> void {
    log::error(
        lc_tiles, "tile {}.{} cannot be stored: {}", tile.x, tile.y, ::vw::content::describe(error)
    );
    count_(&tile_generator_stats::failures);
    finish_({.tile = tile, .known = false, .generated = false, .directory = {}});
}

auto tile_generator::run_(
    job& work
) -> void {
    const auto started = std::chrono::steady_clock::now();
    const auto stage   = work.stage;
    switch (stage) {
        case job_stage::probe:
            probe_(work.tile);
            break;
        case job_stage::column:
            column_(work.build, work.index);
            break;
        case job_stage::decorate:
            decorate_(work.build);
            break;
        case job_stage::encode:
            encode_(work.build, work.index);
            break;
        case job_stage::seal:
            seal_(*work.build);
            break;
    }
    const float64 spent =
        std::chrono::duration<float64, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    const std::scoped_lock lock{mutex_};
    stats_.stage_ms[static_cast<std::size_t>(stage)] += spent;
}

auto tile_generator::probe_(
    tile_coord tile
) -> void {
    if (!inside_world_tiles(tile)) {
        finish_({.tile = tile, .known = true, .generated = false, .directory = {}});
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
        count_(&tile_generator_stats::failures);
        finish_({.tile = tile, .known = false, .generated = false, .directory = {}});
        return;
    }
    if (*stored) {
        count_(&tile_generator_stats::tiles_read);
        finish_(
            {.tile = tile, .known = true, .generated = false, .directory = (*stored)->directory()}
        );
        return;
    }
    if (!generator_) {
        finish_({.tile = tile, .known = false, .generated = false, .directory = {}});
        return;
    }

    auto build     = std::make_shared<tile_build>();
    build->tile    = tile;
    build->started = std::chrono::steady_clock::now();
    build->remaining.store(tile_columns);
    for (int32 index = 0; index < tile_columns; ++index) {
        submit_({.stage = job_stage::column, .tile = tile, .build = build, .index = index});
    }
}

auto tile_generator::column_(
    const std::shared_ptr<tile_build>& build, int32 index
) -> void {
    const vec2i coord =
        (build->tile * tile_chunks) + vec2i{index % tile_chunks, index / tile_chunks};
    build->columns[static_cast<std::size_t>(index)] = run_generator_(coord);
    if (build->remaining.fetch_sub(1) == 1) {
        submit_({.stage = job_stage::decorate, .tile = build->tile, .build = build, .index = 0});
    }
}

auto tile_generator::decorate_(
    const std::shared_ptr<tile_build>& build
) -> void {
    if (decorator_) {
        decorator_->decorate(build->tile, build->columns);
        for (auto& column : build->columns) {
            std::erase_if(column.chunks, [](const terrain_chunk_draft& chunk) {
                return !inside_world_height(chunk.coord.y);
            });
            std::erase_if(column.solid, [](const solid_level& level) {
                return !inside_world_height(level.y);
            });
            sort_by_height(column.chunks);
            std::ranges::sort(column.solid, {}, &solid_level::y);
        }
    }
    build->remaining.store(tile_columns);
    for (int32 index = 0; index < tile_columns; ++index) {
        submit_({.stage = job_stage::encode, .tile = build->tile, .build = build, .index = index});
    }
}

auto tile_generator::encode_(
    const std::shared_ptr<tile_build>& build, int32 index
) -> void {
    const auto fail = [&](::vw::content::store_error error) {
        build->error.store(static_cast<uint8>(error));
        build->failed.store(true);
    };
    auto& column = build->columns[static_cast<std::size_t>(index)];
    if (!build->failed.load() && !column.empty()) {
        auto& slots = build->encoded[static_cast<std::size_t>(index)];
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
            auto encoded = encode_chunk({
                .voxels   = chunk.voxels.read(),
                .cover    = &chunk.cover,
                .fixtures = chunk.fixtures,
            });
            if (!encoded) {
                fail(encoded.error());
                break;
            }
            slots.push_back({.slot = *slot, .chunk = std::move(*encoded)});
        }
        if (auto tops = ::vw::content::encode_top_map(tops_of(column))) {
            build->tops[static_cast<std::size_t>(index)] = std::move(*tops);
        } else {
            fail(tops.error());
        }
    }
    column = {};
    if (build->remaining.fetch_sub(1) == 1) {
        submit_({.stage = job_stage::seal, .tile = build->tile, .build = build, .index = 0});
    }
}

auto tile_generator::seal_(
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
    change.set_regions(generator_->regions_of(tile));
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

auto tile_generator::run_generator_(
    vec2i coord
) -> terrain_column_draft {
    terrain_context context{.cx = coord.x, .cz = coord.y, .voxels_per_cell = 1, .chunks = {}};
    const auto started = std::chrono::steady_clock::now();
    generator_->generate(context);
    {
        const std::scoped_lock lock{mutex_};
        stats_.generator_ms +=
            std::chrono::duration<float64, std::milli>(std::chrono::steady_clock::now() - started)
                .count();
        stats_.generated_chunks += context.chunks.size();
    }
    auto dropped = std::erase_if(context.chunks, [](const terrain_chunk_draft& chunk) {
        return !inside_world_height(chunk.coord.y);
    });
    dropped += std::erase_if(context.solid, [](const solid_level& level) {
        return !inside_world_height(level.y);
    });
    if (dropped > 0) {
        count_(&tile_generator_stats::dropped_chunks, dropped);
    }
    count_(&tile_generator_stats::columns_generated);
    terrain_column_draft column{
        .coord = coord, .chunks = std::move(context.chunks), .solid = std::move(context.solid)
    };
    fold_solid(column);
    sort_by_height(column.chunks);
    return column;
}

}  // namespace vw::ecs
