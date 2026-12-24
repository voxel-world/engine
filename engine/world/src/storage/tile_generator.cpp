module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::chunk_of_slot;
using ::vw::content::chunk_slot;
using ::vw::content::decode_chunk;
using ::vw::content::encode_chunk;
using ::vw::content::inside_world_columns;
using ::vw::content::inside_world_height;
using ::vw::content::inside_world_tiles;
using ::vw::content::light_field;
using ::vw::content::model_view;
using ::vw::content::stored_slot;
using ::vw::content::tile_chunks;
using ::vw::content::tile_coord;
using ::vw::content::tile_image;
using ::vw::content::tile_of_column;

namespace {

constexpr log::log_category lc_tiles{"tile_generator"};
constexpr int32 grid_side    = tile_chunks + (2 * tile_ring);
constexpr int32 grid_columns = grid_side * grid_side;
constexpr int32 tile_columns = tile_chunks * tile_chunks;
constexpr int32 sky_lanes    = 8;

auto grid_index(
    int32 lx, int32 lz
) -> std::size_t {
    return static_cast<std::size_t>(((lz + tile_ring) * grid_side) + lx + tile_ring);
}

auto grid_offset(
    int32 index
) -> vec2i {
    return {(index % grid_side) - tile_ring, (index / grid_side) - tile_ring};
}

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
    if (chunk.sky &&
        !(chunk.sky->is_uniform() && chunk.sky->uniform_level() == light_field::max_level)) {
        return false;
    }
    return pages_all(chunk.voxels.read(), [](const auto& page) {
        return page.colors.is_uniform() && page.colors.uniform.is_empty() &&
            page.states.is_uniform() && page.states.uniform == voxel_state{};
    });
}

auto fully_solid(
    const terrain_chunk_draft& chunk
) -> bool {
    return pages_all(chunk.voxels.read(), [](const auto& page) {
        return page.colors.is_uniform() && !page.colors.uniform.is_empty();
    });
}

auto sort_by_height(
    std::vector<terrain_chunk_draft>& chunks
) -> void {
    std::ranges::sort(chunks, {}, [](const terrain_chunk_draft& chunk) { return chunk.coord.y; });
}

auto level_of(
    const std::vector<terrain_chunk_draft>& stack, int32 y
) -> const terrain_chunk_draft* {
    const auto found =
        std::ranges::lower_bound(stack, y, {}, [](const auto& chunk) { return chunk.coord.y; });
    return found != stack.end() && found->coord.y == y ? &*found : nullptr;
}

auto solid_of(
    const ::vw::content::encoded_chunk& chunk
) -> std::optional<voxel> {
    if (chunk.kind != ::vw::content::stored_chunk_kind::uniform ||
        chunk.uniform.value.color.is_empty() || chunk.uniform.state != voxel_state{}) {
        return std::nullopt;
    }
    return chunk.uniform.value;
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
        .uniform = {.value = value, .state = {}, .sky = uint8{0}},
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

auto generation_limit(
    task_executor& jobs
) -> uint32 {
    const uint32 workers = jobs.get_stats().workers;
    return workers > 1 ? workers - 1 : 1;
}

}  // namespace

struct tile_generator::tile_build {
    tile_coord tile{};
    std::chrono::steady_clock::time_point started{};
    std::vector<terrain_column_draft> grid =
        std::vector<terrain_column_draft>(static_cast<std::size_t>(grid_columns));
    std::vector<std::vector<stored_slot>> encoded =
        std::vector<std::vector<stored_slot>>(static_cast<std::size_t>(tile_columns));
    std::vector<std::vector<terrain_chunk_draft>> gaps =
        std::vector<std::vector<terrain_chunk_draft>>(static_cast<std::size_t>(tile_columns));
    std::atomic<int32> remaining{0};
    std::atomic<int32> next_sky{0};
    std::atomic<bool> failed{false};
    std::atomic<uint8> error{0};
};

tile_generator::tile_generator(
    std::shared_ptr<::vw::content::world_store> store,
    std::unique_ptr<terrain_generator> generator,
    task_executor& jobs,
    int32 world_units_per_voxel,
    uint64 cache_limit
)
    : store_{std::move(store)}
    , generator_{std::move(generator)}
    , executor_{&jobs}
    , units_{world_units_per_voxel}
    , cache_{cache_limit}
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
    copy.cache = cache_.stats();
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
        case job_stage::sky:
            sky_(work.build);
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
    auto stored = store_->load_tile(tile);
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
    build->remaining.store(grid_columns);
    for (int32 index = 0; index < grid_columns; ++index) {
        submit_({.stage = job_stage::column, .tile = tile, .build = build, .index = index});
    }
}

auto tile_generator::column_(
    const std::shared_ptr<tile_build>& build, int32 index
) -> void {
    const vec2i offset = grid_offset(index);
    const vec2i coord  = (build->tile * tile_chunks) + offset;
    const bool inner =
        offset.x >= 0 && offset.y >= 0 && offset.x < tile_chunks && offset.y < tile_chunks;
    auto& column = build->grid[static_cast<std::size_t>(index)];
    column.coord = coord;
    if (inside_world_columns(coord)) {
        column = inner ? inner_column_(coord) : ring_column_(coord);
    }
    if (build->remaining.fetch_sub(1) == 1) {
        submit_({.stage = job_stage::decorate, .tile = build->tile, .build = build, .index = 0});
    }
}

auto tile_generator::decorate_(
    const std::shared_ptr<tile_build>& build
) -> void {
    const vec2i origin = build->tile * tile_chunks;
    if (decorator_) {
        std::vector<terrain_column_draft> columns;
        columns.reserve(static_cast<std::size_t>(tile_columns));
        for (int32 lz = 0; lz < tile_chunks; ++lz) {
            for (int32 lx = 0; lx < tile_chunks; ++lx) {
                columns.push_back(std::move(build->grid[grid_index(lx, lz)]));
            }
        }
        decorator_->decorate(build->tile, columns);
        for (auto& column : columns) {
            const vec2i local = column.coord - origin;
            std::erase_if(column.chunks, [](const terrain_chunk_draft& chunk) {
                return !inside_world_height(chunk.coord.y);
            });
            std::erase_if(column.solid, [](const solid_level& level) {
                return !inside_world_height(level.y);
            });
            sort_by_height(column.chunks);
            std::ranges::sort(column.solid, {}, &solid_level::y);
            build->grid[grid_index(local.x, local.y)] = std::move(column);
        }
    }
    build->remaining.store(tile_columns);
    build->next_sky.store(0);
    for (int32 lane = 0; lane < sky_lanes; ++lane) {
        submit_({.stage = job_stage::sky, .tile = build->tile, .build = build, .index = lane});
    }
}

auto tile_generator::bake_column_(
    tile_build& build, int32 lx, int32 lz, sky_bake_scratch& scratch
) -> void {
    auto& middle = build.grid[grid_index(lx, lz)];
    if (middle.chunks.empty()) {
        return;
    }
    const auto lowest = [](const terrain_column_draft& column) {
        int32 y = std::numeric_limits<int32>::max();
        if (!column.chunks.empty()) {
            y = column.chunks.front().coord.y;
        }
        if (!column.solid.empty()) {
            y = std::min(y, column.solid.front().y);
        }
        return y;
    };
    const auto highest = [](const terrain_column_draft& column) {
        int32 y = std::numeric_limits<int32>::lowest();
        if (!column.chunks.empty()) {
            y = column.chunks.back().coord.y;
        }
        if (!column.solid.empty()) {
            y = std::max(y, column.solid.back().y);
        }
        return y;
    };
    int32 bottom = std::numeric_limits<int32>::max();
    int32 top    = std::numeric_limits<int32>::lowest();
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto& near = build.grid[grid_index(lx + dx, lz + dz)];
            if (!near.empty()) {
                bottom = std::min(bottom, lowest(near));
                top    = std::max(top, highest(near));
            }
        }
    }
    for (int32 y = top; y >= bottom; --y) {
        bool sealed = true;
        for (int32 dz = -1; dz <= 1 && sealed; ++dz) {
            for (int32 dx = -1; dx <= 1 && sealed; ++dx) {
                const auto& near = build.grid[grid_index(lx + dx, lz + dz)];
                if (near.solid_at(y) != nullptr) {
                    continue;
                }
                const auto* held = level_of(near.chunks, y);
                sealed           = held != nullptr && fully_solid(*held);
            }
        }
        if (sealed) {
            bottom = y;
            break;
        }
    }

    std::deque<::vw::content::model_draft> rocks;
    std::array<std::vector<model_view>, 9> stacks;
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto& near = build.grid[grid_index(lx + dx, lz + dz)];
            auto& stack      = stacks[static_cast<std::size_t>(((dz + 1) * 3) + dx + 1)];
            if (near.empty() || highest(near) < bottom) {
                continue;
            }
            stack.resize(static_cast<std::size_t>(highest(near) - bottom + 1));
            for (const auto& chunk : near.chunks) {
                if (chunk.coord.y >= bottom) {
                    stack[static_cast<std::size_t>(chunk.coord.y - bottom)] = chunk.voxels.read();
                }
            }
            for (const auto& level : near.solid) {
                if (level.y < bottom) {
                    continue;
                }
                auto rock = ::vw::content::model_draft::create(
                    vec3i{::vw::content::chunk_volume::side}, units_
                );
                if (!rock) {
                    continue;
                }
                static_cast<void>(rock->fill(level.value));
                rocks.push_back(std::move(*rock));
                stack[static_cast<std::size_t>(level.y - bottom)] = rocks.back().read();
            }
        }
    }
    auto fields = bake_sky_stacks(stacks, scratch);
    auto& gaps  = build.gaps[static_cast<std::size_t>((lz * tile_chunks) + lx)];
    for (std::size_t level = 0; level < fields.size(); ++level) {
        const int32 y = bottom + static_cast<int32>(level);
        if (level_of(middle.chunks, y) != nullptr || middle.solid_at(y) != nullptr ||
            (fields[level].is_uniform() &&
             fields[level].uniform_level() == light_field::max_level)) {
            continue;
        }
        auto air =
            ::vw::content::model_draft::create(vec3i{::vw::content::chunk_volume::side}, units_);
        if (!air) {
            build.error.store(static_cast<uint8>(::vw::content::store_error::malformed));
            build.failed.store(true);
            return;
        }
        gaps.push_back(
            {.coord    = {middle.coord.x, y, middle.coord.y},
             .voxels   = std::move(*air),
             .cover    = {},
             .sky      = std::move(fields[level]),
             .fixtures = {}}
        );
    }
    for (auto& chunk : middle.chunks) {
        if (chunk.coord.y < bottom) {
            chunk.sky = light_field{0};
            continue;
        }
        chunk.sky = std::move(fields[static_cast<std::size_t>(chunk.coord.y - bottom)]);
    }
}

auto tile_generator::sky_(
    const std::shared_ptr<tile_build>& build
) -> void {
    auto scratch = take_scratch_();
    for (int32 index = build->next_sky.fetch_add(1); index < tile_columns;
         index       = build->next_sky.fetch_add(1)) {
        if (!build->failed.load()) {
            bake_column_(*build, index % tile_chunks, index / tile_chunks, *scratch);
        }
        submit_({.stage = job_stage::encode, .tile = build->tile, .build = build, .index = index});
    }
    return_scratch_(std::move(scratch));
}

auto tile_generator::encode_(
    const std::shared_ptr<tile_build>& build, int32 index
) -> void {
    const int32 lx = index % tile_chunks;
    const int32 lz = index / tile_chunks;
    if (!build->failed.load()) {
        auto& slots        = build->encoded[static_cast<std::size_t>(index)];
        const auto& column = build->grid[grid_index(lx, lz)];
        for (const auto& level : column.solid) {
            if (const auto slot = chunk_slot({column.coord.x, level.y, column.coord.y})) {
                slots.push_back({.slot = *slot, .chunk = solid_record(level.value)});
            }
        }
        const auto& gaps = build->gaps[static_cast<std::size_t>(index)];
        for (const auto* chunks : {&column.chunks, &gaps}) {
            for (const auto& chunk : *chunks) {
                const auto slot = chunk_slot(chunk.coord);
                if (!slot || known_open_air(chunk)) {
                    continue;
                }
                auto encoded = encode_chunk({
                    .voxels   = chunk.voxels.read(),
                    .sky      = chunk.sky ? &*chunk.sky : nullptr,
                    .cover    = &chunk.cover,
                    .fixtures = chunk.fixtures,
                });
                if (!encoded) {
                    build->error.store(static_cast<uint8>(encoded.error()));
                    build->failed.store(true);
                    break;
                }
                slots.push_back({.slot = *slot, .chunk = std::move(*encoded)});
            }
            if (build->failed.load()) {
                break;
            }
        }
        build->gaps[static_cast<std::size_t>(index)].clear();
    }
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
    std::vector<stored_slot> slots;
    for (auto& column : build.encoded) {
        std::ranges::move(column, std::back_inserter(slots));
    }
    std::ranges::sort(slots, {}, &stored_slot::slot);
    build.grid.clear();
    build.encoded.clear();

    auto regions = generator_->regions_of(tile);
    auto written = store_->update_tile(tile, [&](tile_image& image) {
        image.chunks  = std::move(slots);
        image.regions = regions;
    });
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

auto tile_generator::decode_cached_(
    std::span<const cached_chunk> chunks, vec2i coord
) -> terrain_column_draft {
    terrain_column_draft column{.coord = coord, .chunks = {}, .solid = {}};
    for (const auto& held : chunks) {
        if (const auto rock = solid_of(held.chunk)) {
            column.solid.push_back({.y = held.y, .value = *rock});
            continue;
        }
        auto decoded = decode_chunk(held.chunk, units_);
        if (!decoded) {
            return run_generator_(coord);
        }
        column.chunks.push_back({
            .coord    = {coord.x, held.y, coord.y},
            .voxels   = std::move(decoded->voxels),
            .cover    = std::move(decoded->cover),
            .sky      = std::nullopt,
            .fixtures = {},
        });
    }
    sort_by_height(column.chunks);
    std::ranges::sort(column.solid, {}, &solid_level::y);
    return column;
}

auto tile_generator::remember_column_(
    const terrain_column_draft& column
) -> void {
    std::vector<cached_chunk> encoded;
    encoded.reserve(column.chunks.size() + column.solid.size());
    for (const auto& chunk : column.chunks) {
        auto packed = encode_chunk({.voxels = chunk.voxels.read(), .cover = &chunk.cover});
        if (!packed) {
            return;
        }
        encoded.push_back({.y = chunk.coord.y, .chunk = std::move(*packed)});
    }
    for (const auto& level : column.solid) {
        encoded.push_back({.y = level.y, .chunk = solid_record(level.value)});
    }
    cache_.put(column.coord, std::move(encoded));
}

auto tile_generator::ring_column_(
    vec2i coord
) -> terrain_column_draft {
    const tile_coord owner = tile_of_column(coord);
    if (auto stored = store_->load_tile(owner); stored && *stored) {
        count_(&tile_generator_stats::ring_from_files);
        terrain_column_draft column{.coord = coord, .chunks = {}, .solid = {}};
        for (const auto& held : (*stored)->chunks) {
            const vec3i chunk = chunk_of_slot(owner, held.slot);
            if (chunk.x != coord.x || chunk.z != coord.y) {
                continue;
            }
            if (const auto rock = solid_of(held.chunk)) {
                column.solid.push_back({.y = chunk.y, .value = *rock});
                continue;
            }
            auto decoded = decode_stored_chunk(**stored, chunk, units_);
            if (decoded && *decoded) {
                column.chunks.push_back(std::move(**decoded));
            }
        }
        sort_by_height(column.chunks);
        std::ranges::sort(column.solid, {}, &solid_level::y);
        return column;
    }
    if (auto cached = cache_.find(coord)) {
        count_(&tile_generator_stats::ring_from_cache);
        return decode_cached_(*cached, coord);
    }
    count_(&tile_generator_stats::ring_generated);
    auto column = run_generator_(coord);
    remember_column_(column);
    return column;
}

auto tile_generator::inner_column_(
    vec2i coord
) -> terrain_column_draft {
    if (auto cached = cache_.find(coord)) {
        count_(&tile_generator_stats::inner_from_cache);
        return decode_cached_(*cached, coord);
    }
    return run_generator_(coord);
}

auto tile_generator::take_scratch_() -> std::unique_ptr<sky_bake_scratch> {
    const std::scoped_lock lock{scratch_mutex_};
    if (idle_scratch_.empty()) {
        return std::make_unique<sky_bake_scratch>();
    }
    auto scratch = std::move(idle_scratch_.back());
    idle_scratch_.pop_back();
    return scratch;
}

auto tile_generator::return_scratch_(
    std::unique_ptr<sky_bake_scratch> scratch
) -> void {
    const std::scoped_lock lock{scratch_mutex_};
    idle_scratch_.push_back(std::move(scratch));
}

auto tile_generator::trim_scratch() -> void {
    constexpr std::size_t kept_scratch = 4;
    std::vector<std::unique_ptr<sky_bake_scratch>> released;
    {
        const std::scoped_lock lock{scratch_mutex_};
        if (idle_scratch_.size() <= kept_scratch) {
            return;
        }
        released.assign(
            std::make_move_iterator(idle_scratch_.begin() + kept_scratch),
            std::make_move_iterator(idle_scratch_.end())
        );
        idle_scratch_.resize(kept_scratch);
    }
}

}  // namespace vw::ecs
