module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::chunk_of_slot;
using ::vw::content::chunk_slot;
using ::vw::content::decode_chunk;
using ::vw::content::encode_chunk;
using ::vw::content::inside_world_height;
using ::vw::content::light_field;
using ::vw::content::model_view;
using ::vw::content::stored_chunk_kind;
using ::vw::content::tile_chunks;
using ::vw::content::tile_coord;
using ::vw::content::tile_image;
using ::vw::content::tile_of_column;

namespace {

constexpr log::log_category lc_tiles{"tile_generator"};
constexpr int32 grid_side = tile_chunks + (2 * tile_ring);

auto grid_index(
    int32 lx, int32 lz
) -> std::size_t {
    return static_cast<std::size_t>(((lz + tile_ring) * grid_side) + lx + tile_ring);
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
    const auto view   = chunk.voxels.read();
    const int32 pages = light_field::pages_side;
    for (int32 z = 0; z < pages; ++z) {
        for (int32 y = 0; y < pages; ++y) {
            for (int32 x = 0; x < pages; ++x) {
                const auto page = view.page_at({x, y, z});
                if (!page.colors.is_uniform() || !page.colors.uniform.is_empty() ||
                    !page.states.is_uniform() || page.states.uniform != voxel_state{}) {
                    return false;
                }
            }
        }
    }
    return true;
}

auto sort_by_height(
    std::vector<terrain_chunk_draft>& chunks
) -> void {
    std::ranges::sort(chunks, {}, [](const terrain_chunk_draft& chunk) { return chunk.coord.y; });
}

}  // namespace

tile_generator::tile_generator(
    std::shared_ptr<::vw::content::world_store> store,
    std::unique_ptr<terrain_generator> generator,
    int32 world_units_per_voxel,
    uint64 cache_limit
)
    : store_{std::move(store)}
    , generator_{std::move(generator)}
    , units_{world_units_per_voxel}
    , cache_{cache_limit} {}

tile_generator::~tile_generator() {
    const std::scoped_lock lock{gate_->mutex};
    gate_->open = false;
}

auto tile_generator::set_decorator(
    std::shared_ptr<tile_decorator> decorator
) -> void {
    decorator_ = std::move(decorator);
}

auto tile_generator::count_(
    uint64 tile_generator_stats::* field, uint64 amount
) -> void {
    const std::scoped_lock lock{stats_mutex_};
    stats_.*field += amount;
}

auto tile_generator::stats() const -> tile_generator_stats {
    tile_generator_stats copy;
    {
        const std::scoped_lock lock{stats_mutex_};
        copy = stats_;
    }
    copy.cache = cache_.stats();
    return copy;
}

auto tile_generator::load(
    vec2i coord, const resubmit& again
) -> column_load_result {
    const tile_coord tile = tile_of_column(coord);
    const auto empty      = [&] {
        auto column   = std::make_unique<terrain_column_draft>();
        column->coord = coord;
        return column_load_result{.status = column_load_status::ready, .column = std::move(column)};
    };

    if (store_->defer_while_held(tile, [gate = gate_, again, coord] {
            const std::scoped_lock lock{gate->mutex};
            if (gate->open) {
                again(coord);
            }
        })) {
        count_(&tile_generator_stats::columns_deferred);
        return {.status = column_load_status::deferred, .column = nullptr};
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
        return empty();
    }
    if (*stored) {
        count_(&tile_generator_stats::columns_loaded);
        return {.status = column_load_status::ready, .column = read_column_(**stored, coord)};
    }
    if (!generator_) {
        return empty();
    }

    {
        const std::scoped_lock lock{building_mutex_};
        if (const auto found = building_.find(tile); found != building_.end()) {
            found->second.push_back(coord);
            return {.status = column_load_status::deferred, .column = nullptr};
        }
        building_[tile];
    }

    auto built =
        [&] -> std::expected<std::shared_ptr<const tile_image>, ::vw::content::store_error> {
        if (auto again_stored = store_->load_tile(tile); !again_stored || *again_stored) {
            return again_stored;
        }
        return generate_tile_(tile);
    }();

    std::vector<vec2i> waiting;
    {
        const std::scoped_lock lock{building_mutex_};
        waiting = std::move(building_[tile]);
        building_.erase(tile);
    }
    for (const vec2i other : waiting) {
        again(other);
    }

    if (!built) {
        log::error(
            lc_tiles,
            "tile {}.{} cannot be stored: {}",
            tile.x,
            tile.y,
            ::vw::content::describe(built.error())
        );
        count_(&tile_generator_stats::failures);
        return empty();
    }
    count_(&tile_generator_stats::columns_loaded);
    return {.status = column_load_status::ready, .column = read_column_(**built, coord)};
}

auto tile_generator::read_column_(
    const tile_image& image, vec2i coord
) -> std::unique_ptr<terrain_column_draft> {
    auto column   = std::make_unique<terrain_column_draft>();
    column->coord = coord;
    for (const auto& stored : image.chunks) {
        const vec3i chunk = chunk_of_slot(image.coord, stored.slot);
        if (chunk.x != coord.x || chunk.z != coord.y) {
            continue;
        }
        auto decoded = decode_chunk(stored.chunk, units_);
        if (!decoded) {
            log::error(
                lc_tiles,
                "chunk {} {} {} is damaged: {}",
                chunk.x,
                chunk.y,
                chunk.z,
                ::vw::content::describe(decoded.error())
            );
            count_(&tile_generator_stats::failures);
            continue;
        }
        column->chunks.push_back({
            .coord    = chunk,
            .voxels   = std::move(decoded->voxels),
            .cover    = std::move(decoded->cover),
            .sky      = std::move(decoded->sky),
            .fixtures = std::move(decoded->fixtures),
        });
    }
    return column;
}

auto tile_generator::run_generator_(
    vec2i coord
) -> std::vector<terrain_chunk_draft> {
    terrain_context context{.cx = coord.x, .cz = coord.y, .voxels_per_cell = 1, .chunks = {}};
    generator_->generate(context);
    const auto dropped = std::erase_if(context.chunks, [](const terrain_chunk_draft& chunk) {
        return !inside_world_height(chunk.coord.y);
    });
    if (dropped > 0) {
        count_(&tile_generator_stats::dropped_chunks, dropped);
    }
    sort_by_height(context.chunks);
    return std::move(context.chunks);
}

auto tile_generator::decode_cached_(
    std::span<const cached_chunk> chunks, vec2i coord
) -> std::vector<terrain_chunk_draft> {
    std::vector<terrain_chunk_draft> drafts;
    for (const auto& held : chunks) {
        auto decoded = decode_chunk(held.chunk, units_);
        if (!decoded) {
            return run_generator_(coord);
        }
        drafts.push_back({
            .coord    = {coord.x, held.y, coord.y},
            .voxels   = std::move(decoded->voxels),
            .cover    = std::move(decoded->cover),
            .sky      = std::nullopt,
            .fixtures = {},
        });
    }
    return drafts;
}

auto tile_generator::remember_column_(
    vec2i coord, const std::vector<terrain_chunk_draft>& chunks
) -> void {
    std::vector<cached_chunk> encoded;
    encoded.reserve(chunks.size());
    for (const auto& chunk : chunks) {
        auto packed = encode_chunk({.voxels = chunk.voxels.read(), .cover = &chunk.cover});
        if (!packed) {
            return;
        }
        encoded.push_back({.y = chunk.coord.y, .chunk = std::move(*packed)});
    }
    cache_.put(coord, std::move(encoded));
}

auto tile_generator::ring_column_(
    vec2i coord
) -> std::vector<terrain_chunk_draft> {
    const tile_coord owner = tile_of_column(coord);
    if (auto stored = store_->load_tile(owner); stored && *stored) {
        count_(&tile_generator_stats::ring_from_files);
        auto column = read_column_(**stored, coord);
        sort_by_height(column->chunks);
        return std::move(column->chunks);
    }
    if (auto cached = cache_.find(coord)) {
        count_(&tile_generator_stats::ring_from_cache);
        return decode_cached_(*cached, coord);
    }
    count_(&tile_generator_stats::ring_generated);
    auto chunks = run_generator_(coord);
    remember_column_(coord, chunks);
    return chunks;
}

auto tile_generator::inner_column_(
    vec2i coord
) -> std::vector<terrain_chunk_draft> {
    if (auto cached = cache_.find(coord)) {
        count_(&tile_generator_stats::inner_from_cache);
        return decode_cached_(*cached, coord);
    }
    return run_generator_(coord);
}

auto tile_generator::bake_sky_(
    std::span<std::vector<terrain_chunk_draft>> grid
) -> void {
    sky_bake_scratch space;
    for (int32 lz = 0; lz < tile_chunks; ++lz) {
        for (int32 lx = 0; lx < tile_chunks; ++lx) {
            auto& middle = grid[grid_index(lx, lz)];
            if (middle.empty()) {
                continue;
            }
            int32 bottom = std::numeric_limits<int32>::max();
            for (int32 dz = -1; dz <= 1; ++dz) {
                for (int32 dx = -1; dx <= 1; ++dx) {
                    const auto& near = grid[grid_index(lx + dx, lz + dz)];
                    if (!near.empty()) {
                        bottom = std::min(bottom, near.front().coord.y);
                    }
                }
            }
            std::array<std::vector<model_view>, 9> stacks;
            for (int32 dz = -1; dz <= 1; ++dz) {
                for (int32 dx = -1; dx <= 1; ++dx) {
                    const auto& near = grid[grid_index(lx + dx, lz + dz)];
                    auto& stack      = stacks[static_cast<std::size_t>(((dz + 1) * 3) + dx + 1)];
                    if (near.empty()) {
                        continue;
                    }
                    stack.resize(static_cast<std::size_t>(near.back().coord.y - bottom + 1));
                    for (const auto& chunk : near) {
                        stack[static_cast<std::size_t>(chunk.coord.y - bottom)] =
                            chunk.voxels.read();
                    }
                }
            }
            auto fields = bake_sky_stacks(stacks, space);
            for (auto& chunk : middle) {
                chunk.sky = std::move(fields[static_cast<std::size_t>(chunk.coord.y - bottom)]);
            }
        }
    }
}

auto tile_generator::generate_tile_(
    tile_coord tile
) -> std::expected<std::shared_ptr<const tile_image>, ::vw::content::store_error> {
    const auto started = std::chrono::steady_clock::now();
    const vec2i origin{tile.x * tile_chunks, tile.y * tile_chunks};

    std::vector<std::vector<terrain_chunk_draft>> grid(
        static_cast<std::size_t>(grid_side * grid_side)
    );
    for (int32 lz = -tile_ring; lz < tile_chunks + tile_ring; ++lz) {
        for (int32 lx = -tile_ring; lx < tile_chunks + tile_ring; ++lx) {
            const vec2i coord        = origin + vec2i{lx, lz};
            const bool inner         = lx >= 0 && lz >= 0 && lx < tile_chunks && lz < tile_chunks;
            grid[grid_index(lx, lz)] = inner ? inner_column_(coord) : ring_column_(coord);
        }
    }

    bake_sky_(grid);

    std::vector<terrain_column_draft> columns;
    columns.reserve(static_cast<std::size_t>(tile_chunks * tile_chunks));
    for (int32 lz = 0; lz < tile_chunks; ++lz) {
        for (int32 lx = 0; lx < tile_chunks; ++lx) {
            columns.push_back({
                .coord  = origin + vec2i{lx, lz},
                .chunks = std::move(grid[grid_index(lx, lz)]),
            });
        }
    }
    grid.clear();
    if (decorator_) {
        decorator_->decorate(tile, columns);
    }

    std::vector<::vw::content::stored_slot> slots;
    for (const auto& column : columns) {
        for (const auto& chunk : column.chunks) {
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
                return std::unexpected(encoded.error());
            }
            slots.push_back({.slot = *slot, .chunk = std::move(*encoded)});
        }
    }
    std::ranges::sort(slots, {}, &::vw::content::stored_slot::slot);

    auto written =
        store_->update_tile(tile, [&](tile_image& image) { image.chunks = std::move(slots); });
    if (!written) {
        return written;
    }

    const auto elapsed =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    {
        const std::scoped_lock lock{stats_mutex_};
        ++stats_.tiles_generated;
        stats_.last_tile_ms = elapsed;
        stats_.max_tile_ms  = std::max(stats_.max_tile_ms, elapsed);
    }
    return written;
}

}  // namespace vw::ecs
