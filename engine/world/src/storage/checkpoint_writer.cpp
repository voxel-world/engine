module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::chunk_of_slot;
using ::vw::content::chunk_slot;
using ::vw::content::encode_chunk;
using ::vw::content::tile_of_chunk;

namespace {

constexpr log::log_category lc_saver{"checkpoint"};
constexpr float32 step_ms       = 0.1F;
constexpr uint32 checks_at_once = 16;

auto checkpoint_tops(
    const world_grid& grid, vec2i column
) -> ::vw::content::top_map_ptr {
    const auto base = grid.tops_of(column);
    if (!base || grid.moving_cells().empty()) {
        return base;
    }
    std::shared_ptr<::vw::content::top_map> actual;
    for (const auto& grain : grid.moving_cells()) {
        const auto at = grain.move.to;
        if (vec2i{at.x >> 6, at.z >> 6} != column) {
            continue;
        }
        if (!actual) {
            actual = std::make_shared<::vw::content::top_map>(*base);
        }
        if (at.y > actual->at(at.x & 63, at.z & 63)) {
            actual->set(at.x & 63, at.z & 63, at.y);
        }
    }
    if (actual) {
        actual->settle();
        return actual;
    }
    return base;
}

auto open_air(
    const ::vw::content::encoded_chunk& chunk
) -> bool {
    return chunk.kind == ::vw::content::stored_chunk_kind::uniform &&
        chunk.uniform.value.color.is_empty() && chunk.uniform.state == voxel_state{};
}

}  // namespace

checkpoint_writer::checkpoint_writer(
    std::shared_ptr<::vw::content::world_store> store, task_executor& jobs
)
    : store_{std::move(store)}, jobs_{jobs, [this](uint32, tile_job& job) { write_(job); }, 1} {}

checkpoint_writer::~checkpoint_writer() {
    jobs_.wait();
    jobs_.close();
    release_finished_();
    for (const auto& tile : pending_ | std::views::keys) {
        store_->release_writes(tile);
    }
}

auto checkpoint_writer::release_finished_() -> void {
    std::vector<finished_job> done;
    {
        const std::scoped_lock lock{finished_mutex_};
        done.swap(finished_);
    }
    for (const finished_job& job : done) {
        held_.erase(job.serial);
        for (const uint16 slot : job.failed_slots) {
            const vec3i coord = chunk_of_slot(job.tile, slot);
            if (auto* stored = stored_(coord)) {
                *stored = {};
                continue;
            }
            log::error(
                lc_saver,
                "chunk {} {} {} left before its failed save could be retried",
                coord.x,
                coord.y,
                coord.z
            );
        }
    }
}

auto checkpoint_writer::set_fixture_source(
    fixtures_of records, extra_of signature
) -> void {
    fixtures_ = std::move(records);
    extra_    = std::move(signature);
}

auto checkpoint_writer::set_interval(
    float32 seconds
) -> void {
    interval_ = std::max(seconds, 0.0F);
}

auto checkpoint_writer::stored_(
    vec3i coord
) -> chunk_signature* {
    const auto slot = chunk_slot(coord);
    const auto tile = tracked_.find(tile_of_chunk(coord));
    if (!slot || tile == tracked_.end()) {
        return nullptr;
    }
    const auto found = tile->second.find(*slot);
    return found != tile->second.end() ? &found->second : nullptr;
}

auto checkpoint_writer::signature_(
    const world_grid& grid, vec3i coord
) const -> chunk_signature {
    const auto* held = grid.find_chunk(coord);
    if (held == nullptr || held->get_volume() == nullptr) {
        return {};
    }
    const auto& volume = *held->get_volume();
    return {
        .voxels   = volume.read_voxels().revision(),
        .cover    = grid.read_cover(coord).revision(),
        .extra    = extra_ ? extra_(coord) : 0,
        .activity = held->activity_revision(),
    };
}

auto checkpoint_writer::adopt(
    const world_grid& grid, vec3i chunk
) -> void {
    if (const auto slot = chunk_slot(chunk)) {
        tracked_[tile_of_chunk(chunk)].insert_or_assign(*slot, signature_(grid, chunk));
    }
}

auto checkpoint_writer::track(
    vec3i chunk
) -> void {
    if (const auto slot = chunk_slot(chunk)) {
        tracked_[tile_of_chunk(chunk)].try_emplace(*slot);
    }
}

auto checkpoint_writer::forget(
    vec3i chunk
) -> void {
    const auto slot = chunk_slot(chunk);
    const auto tile = tracked_.find(tile_of_chunk(chunk));
    if (!slot || tile == tracked_.end()) {
        return;
    }
    tile->second.erase(*slot);
    if (tile->second.empty()) {
        tracked_.erase(tile);
    }
}

auto checkpoint_writer::capture_(
    const world_grid& grid, vec3i coord, chunk_signature now
) -> void {
    const auto slot  = chunk_slot(coord);
    const auto* held = grid.find_chunk(coord);
    if (!slot || held == nullptr || held->get_volume() == nullptr) {
        return;
    }
    const auto& volume = *held->get_volume();
    auto snapshot      = volume.retained_voxels().valid() ?
             volume.retained_voxels().retain() :
             volume.voxel_resource().snapshot();
    if (!snapshot) {
        const std::scoped_lock lock{stats_mutex_};
        ++stats_.failures;
        return;
    }
    const auto tile = tile_of_chunk(coord);
    saved_chunk saved{
        .slot     = *slot,
        .voxels   = snapshot->read(),
        .cover    = grid.export_cover_payload(coord),
        .fixtures = fixtures_ ? fixtures_(coord) : std::vector<::vw::content::fixture_record>{},
        .metadata = held->metadata_,
    };
    auto [entry, fresh] = pending_.try_emplace(tile);
    if (fresh) {
        store_->hold_writes(tile);
    }
    entry->second.held.push_back(std::move(*snapshot));
    auto& job = entry->second.job;
    job.tile  = tile;
    std::erase_if(job.chunks, [&](const saved_chunk& old) { return old.slot == *slot; });
    job.chunks.push_back(std::move(saved));
    if (auto tops = checkpoint_tops(grid, {coord.x, coord.z})) {
        job.tops.insert_or_assign(vec2i{coord.x, coord.z}, std::move(tops));
    }
    tracked_[tile].insert_or_assign(*slot, now);
    const std::scoped_lock lock{stats_mutex_};
    ++stats_.captured;
}

auto checkpoint_writer::check_chunk_(
    const world_grid& grid, vec3i coord
) -> bool {
    const auto* stored = stored_(coord);
    if (stored == nullptr || !grid.has_chunk(coord)) {
        return false;
    }
    const auto now = signature_(grid, coord);
    if (*stored == now) {
        return false;
    }
    capture_(grid, coord, now);
    capture_column_(grid, coord);
    return true;
}

auto checkpoint_writer::capture_column_(
    const world_grid& grid, vec3i coord
) -> void {
    for (const int32 level : grid.column_levels({coord.x, coord.z})) {
        const vec3i beside{coord.x, level, coord.z};
        const auto* stored = stored_(beside);
        if (level == coord.y || stored == nullptr) {
            continue;
        }
        const auto now = signature_(grid, beside);
        if (*stored != now) {
            capture_(grid, beside, now);
        }
    }
}

auto checkpoint_writer::mark_ready_(
    ::vw::content::tile_coord tile
) -> void {
    if (const auto found = pending_.find(tile); found != pending_.end()) {
        found->second.ready = true;
    }
}

auto checkpoint_writer::submit_ready_() -> void {
    for (auto entry = pending_.begin(); entry != pending_.end();) {
        auto& [tile, waiting] = *entry;
        if (!waiting.ready) {
            ++entry;
            continue;
        }
        const uint64 serial = next_serial_++;
        waiting.job.serial  = serial;
        std::vector<uint16> slots;
        for (const auto& saved : waiting.job.chunks) {
            slots.push_back(saved.slot);
        }
        held_[serial] = std::move(waiting.held);
        queued_.fetch_add(1, std::memory_order_relaxed);
        if (!jobs_.submit(std::move(waiting.job))) {
            store_->release_writes(tile);
            queued_.fetch_sub(1, std::memory_order_relaxed);
            {
                const std::scoped_lock lock{stats_mutex_};
                ++stats_.failures;
            }
            const std::scoped_lock lock{finished_mutex_};
            finished_.push_back({.serial = serial, .tile = tile, .failed_slots = std::move(slots)});
        }
        entry = pending_.erase(entry);
    }
}

auto checkpoint_writer::begin_checkpoint_() -> void {
    waited_ = 0.0F;
    tiles_left_.assign_range(tracked_ | std::views::keys);
    const std::scoped_lock lock{stats_mutex_};
    ++stats_.checkpoints;
    stats_.captured = 0;
}

auto checkpoint_writer::visit_tiles_(
    const world_grid& grid, budget_slice& slice
) -> void {
    while (in_checkpoint() && !slice.exhausted()) {
        if (!tile_now_) {
            tile_now_ = tiles_left_.back();
            tiles_left_.pop_back();
            if (const auto marks = tracked_.find(*tile_now_); marks != tracked_.end()) {
                slots_left_.assign_range(marks->second | std::views::keys);
            }
        }
        for (uint32 check = 0; check < checks_at_once && !slots_left_.empty(); ++check) {
            const auto slot = slots_left_.back();
            slots_left_.pop_back();
            slice.done_one();
            if (check_chunk_(grid, chunk_of_slot(*tile_now_, slot))) {
                break;
            }
        }
        if (slots_left_.empty()) {
            mark_ready_(*tile_now_);
            tile_now_.reset();
        }
    }
}

auto checkpoint_writer::in_checkpoint() const -> bool {
    return tile_now_ || !tiles_left_.empty();
}

auto checkpoint_writer::step(
    const world_grid& grid, frame_budget& budget, float32 dt
) -> void {
    const auto started = std::chrono::steady_clock::now();
    waited_ += std::max(dt, 0.0F);
    release_finished_();
    if (!in_checkpoint() && waited_ >= interval_) {
        begin_checkpoint_();
    }
    if (in_checkpoint()) {
        budget_slice slice{budget, step_ms};
        visit_tiles_(grid, slice);
    }
    submit_ready_();
    note_frame_(started, true);
}

auto checkpoint_writer::note_frame_(
    std::chrono::steady_clock::time_point started, bool fresh
) -> void {
    const float32 spent =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    const std::scoped_lock lock{stats_mutex_};
    stats_.last_frame_ms = fresh ? spent : stats_.last_frame_ms + spent;
    stats_.max_frame_ms  = std::max(stats_.max_frame_ms, stats_.last_frame_ms);
}

auto checkpoint_writer::flush_chunk(
    const world_grid& grid, vec3i chunk
) -> void {
    const auto started = std::chrono::steady_clock::now();
    static_cast<void>(check_chunk_(grid, chunk));
    mark_ready_(tile_of_chunk(chunk));
    forget(chunk);
    note_frame_(started, false);
}

auto checkpoint_writer::flush_all(
    const world_grid& grid
) -> void {
    tiles_left_.clear();
    slots_left_.clear();
    tile_now_.reset();
    waited_ = 0.0F;
    for (const auto& [tile, marks] : tracked_) {
        for (const uint16 slot : marks | std::views::keys | std::ranges::to<std::vector>()) {
            static_cast<void>(check_chunk_(grid, chunk_of_slot(tile, slot)));
        }
        mark_ready_(tile);
    }
    for (auto& waiting : pending_ | std::views::values) {
        waiting.ready = true;
    }
    submit_ready_();
}

auto checkpoint_writer::wait() -> void {
    jobs_.wait();
    release_finished_();
}

auto checkpoint_writer::stats() const -> checkpoint_stats {
    checkpoint_stats copy;
    {
        const std::scoped_lock lock{stats_mutex_};
        copy = stats_;
    }
    copy.queued = queued_.load(std::memory_order_relaxed);
    for (const auto& marks : tracked_ | std::views::values) {
        copy.tracked += static_cast<uint32>(marks.size());
    }
    return copy;
}

auto checkpoint_writer::write_(
    tile_job& job
) -> void {
    const auto started = std::chrono::steady_clock::now();
    std::vector<std::pair<uint16, std::optional<::vw::content::encoded_chunk>>> encoded;
    encoded.reserve(job.chunks.size());
    uint64 failed = 0;
    finished_job outcome{.serial = job.serial, .tile = job.tile, .failed_slots = {}};
    for (auto& saved : job.chunks) {
        const auto sections = saved.metadata.sections();
        auto packed         = encode_chunk({
                    .voxels         = saved.voxels,
                    .cover          = &saved.cover,
                    .fixtures       = saved.fixtures,
                    .other_sections = sections,
        });
        if (!packed) {
            ++failed;
            outcome.failed_slots.push_back(saved.slot);
            continue;
        }
        if (open_air(*packed)) {
            encoded.emplace_back(saved.slot, std::nullopt);
        } else {
            encoded.emplace_back(saved.slot, std::move(*packed));
        }
    }
    job.chunks.clear();

    const vec2i corner   = job.tile * ::vw::content::tile_chunks;
    const auto column_of = [&](uint16 slot) {
        const vec3i chunk = chunk_of_slot(job.tile, slot);
        return vec2i{chunk.x, chunk.z};
    };
    std::vector<std::pair<vec2i, std::vector<uint8>>> tops;
    for (const auto& [column, map] : job.tops) {
        if (auto packed = ::vw::content::encode_top_map(*map)) {
            tops.emplace_back(column, std::move(*packed));
        }
    }
    job.tops.clear();

    uint64 saved_count  = 0;
    uint64 erased_count = 0;
    uint64 commits      = 0;
    const auto commit =
        [&](std::optional<vec2i> only) -> std::expected<void, ::vw::content::store_error> {
        ::vw::content::tile_change change;
        uint64 saved  = 0;
        uint64 erased = 0;
        for (const auto& [slot, chunk] : encoded) {
            if (only && column_of(slot) != *only) {
                continue;
            }
            if (chunk) {
                change.put(slot, *chunk);
                ++saved;
            } else {
                change.erase(slot);
                ++erased;
            }
        }
        for (const auto& [column, packed] : tops) {
            if (!only || column == *only) {
                change.put_tops(column.x - corner.x, column.y - corner.y, packed);
            }
        }
        if (auto written = store_->update_tile(job.tile, change); !written) {
            return std::unexpected(written.error());
        }
        saved_count += saved;
        erased_count += erased;
        ++commits;
        return {};
    };
    const auto reject = [&](std::optional<vec2i> only, ::vw::content::store_error error) {
        log::error(
            lc_saver,
            "tile {}.{} was not saved: {}",
            job.tile.x,
            job.tile.y,
            ::vw::content::describe(error)
        );
        ++failed;
        for (const auto& entry : encoded) {
            if (!only || column_of(entry.first) == *only) {
                outcome.failed_slots.push_back(entry.first);
            }
        }
    };
    if (const auto whole = commit(std::nullopt); !whole) {
        std::set<vec2i, column_order> columns;
        for (const auto& entry : encoded) {
            columns.insert(column_of(entry.first));
        }
        if (whole.error() != ::vw::content::store_error::malformed || columns.size() < 2) {
            reject(std::nullopt, whole.error());
        } else {
            for (const vec2i column : columns) {
                if (const auto alone = commit(column); !alone) {
                    reject(column, alone.error());
                }
            }
        }
    }
    const auto elapsed =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    {
        const std::scoped_lock lock{stats_mutex_};
        stats_.failures += failed;
        stats_.tiles_written += commits;
        stats_.chunks_saved += saved_count;
        stats_.chunks_erased += erased_count;
        stats_.last_write_ms = elapsed;
        stats_.max_write_ms  = std::max(stats_.max_write_ms, elapsed);
    }
    {
        const std::scoped_lock lock{finished_mutex_};
        finished_.push_back(std::move(outcome));
    }
    store_->release_writes(job.tile);
    queued_.fetch_sub(1, std::memory_order_relaxed);
}

}  // namespace vw::ecs
