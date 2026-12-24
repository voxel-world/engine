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

constexpr log::log_category lc_saver{"chunk_saver"};
constexpr uint32 chunks_per_scan = 256;
constexpr float32 scan_share     = 1.0F;
constexpr float32 shortest_round = 0.05F;

auto open_air(
    const ::vw::content::encoded_chunk& chunk
) -> bool {
    return chunk.kind == ::vw::content::stored_chunk_kind::uniform &&
        chunk.uniform.value.color.is_empty() && chunk.uniform.state == voxel_state{};
}

}  // namespace

chunk_saver::chunk_saver(
    std::shared_ptr<::vw::content::world_store> store, task_executor& jobs
)
    : store_{std::move(store)}, jobs_{jobs, [this](uint32, tile_job& job) { write_(job); }, 1} {}

chunk_saver::~chunk_saver() {
    jobs_.wait();
    jobs_.close();
    release_finished_();
}

auto chunk_saver::release_finished_() -> void {
    std::vector<finished_job> done;
    {
        const std::scoped_lock lock{finished_mutex_};
        done.swap(finished_);
    }
    for (const finished_job& job : done) {
        held_.erase(job.serial);
        for (const uint16 slot : job.failed_slots) {
            const vec3i coord = chunk_of_slot(job.tile, slot);
            const auto entry  = tracked_.find(coord);
            if (entry == tracked_.end()) {
                log::error(
                    lc_saver,
                    "chunk {} {} {} left before its failed save could be retried",
                    coord.x,
                    coord.y,
                    coord.z
                );
                continue;
            }
            entry->second.stored     = {};
            entry->second.changed_at = clock_;
        }
    }
}

auto chunk_saver::set_fixture_source(
    fixtures_of records, extra_of signature
) -> void {
    fixtures_ = std::move(records);
    extra_    = std::move(signature);
}

auto chunk_saver::set_quiet_seconds(
    float32 seconds
) -> void {
    quiet_seconds_ = std::max(seconds, 0.0F);
}

auto chunk_saver::signature_(
    const world_grid& grid, vec3i coord
) const -> chunk_signature {
    const auto* held = grid.find_chunk(coord);
    if (held == nullptr || held->get_volume() == nullptr) {
        return {};
    }
    const auto& volume = *held->get_volume();
    return {
        .voxels = volume.read_voxels().revision(),
        .cover  = grid.read_cover(coord).revision(),
        .extra  = extra_ ? extra_(coord) : 0,
    };
}

auto chunk_saver::adopt(
    const world_grid& grid, vec3i chunk
) -> void {
    auto [found, inserted] = tracked_.try_emplace(chunk);
    if (inserted) {
        order_.push_back(chunk);
    }
    const auto now = signature_(grid, chunk);
    found->second  = {.stored = now, .seen = now, .changed_at = clock_};
}

auto chunk_saver::track(
    vec3i chunk
) -> void {
    if (tracked_.try_emplace(chunk, tracked_chunk{.stored = {}, .seen = {}, .changed_at = clock_})
            .second) {
        order_.push_back(chunk);
    }
}

auto chunk_saver::forget(
    vec3i chunk
) -> void {
    if (tracked_.erase(chunk) > 0) {
        const auto at = std::ranges::find(order_, chunk);
        if (at != order_.end()) {
            *at = order_.back();
            order_.pop_back();
        }
    }
}

auto chunk_saver::capture_(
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
    };
    pending_held_[tile].push_back(std::move(*snapshot));
    auto& job = pending_[tile];
    job.tile  = tile;
    std::erase_if(job.chunks, [&](const saved_chunk& old) { return old.slot == *slot; });
    job.chunks.push_back(std::move(saved));
    if (auto tops = grid.tops_of({coord.x, coord.z})) {
        job.tops.insert_or_assign(vec2i{coord.x, coord.z}, std::move(tops));
    }
    tracked_[coord].stored = now;
}

auto chunk_saver::check_chunk_(
    const world_grid& grid, vec3i coord, bool force
) -> void {
    const auto now = signature_(grid, coord);
    auto [found, fresh] =
        tracked_.try_emplace(coord, tracked_chunk{.stored = {}, .seen = now, .changed_at = clock_});
    auto& entry = found->second;
    if (!fresh && entry.seen != now) {
        entry.seen       = now;
        entry.changed_at = clock_;
    }
    if (entry.stored == now) {
        return;
    }
    if (!force && clock_ - entry.changed_at < quiet_seconds_) {
        return;
    }
    capture_(grid, coord, now);
    capture_column_(grid, coord);
}

auto chunk_saver::capture_column_(
    const world_grid& grid, vec3i coord
) -> void {
    for (const int32 level : grid.column_levels({coord.x, coord.z})) {
        const vec3i beside{coord.x, level, coord.z};
        const auto found = tracked_.find(beside);
        if (level == coord.y || found == tracked_.end()) {
            continue;
        }
        const auto now = signature_(grid, beside);
        if (found->second.stored != now) {
            found->second.seen = now;
            capture_(grid, beside, now);
        }
    }
}

auto chunk_saver::submit_pending_() -> void {
    for (auto& [tile, job] : pending_) {
        if (job.chunks.empty()) {
            continue;
        }
        job.serial        = next_serial_++;
        held_[job.serial] = std::move(pending_held_[tile]);
        queued_.fetch_add(1, std::memory_order_relaxed);
        const uint64 serial = job.serial;
        store_->hold_writes(tile);
        if (!jobs_.submit(std::move(job))) {
            store_->release_writes(tile);
            queued_.fetch_sub(1, std::memory_order_relaxed);
            held_.erase(serial);
            const std::scoped_lock lock{stats_mutex_};
            ++stats_.failures;
        }
    }
    pending_.clear();
    pending_held_.clear();
}

auto chunk_saver::scan(
    const world_grid& grid, frame_budget& budget, float32 dt
) -> void {
    static constexpr float32 own_ms = 0.1F;
    const auto started              = std::chrono::steady_clock::now();
    clock_ += std::max(dt, 0.0F);
    release_finished_();
    {
        budget_slice slice{budget, own_ms};
        const float32 round = std::max(quiet_seconds_ * scan_share, shortest_round);
        scan_credit_        = std::min(
            scan_credit_ + (static_cast<float32>(order_.size()) * std::max(dt, 0.0F) / round),
            static_cast<float32>(chunks_per_scan)
        );
        const auto allowed = static_cast<uint32>(scan_credit_);
        uint32 visited     = 0;
        while (!order_.empty() && visited < order_.size() && visited < allowed &&
               !slice.exhausted()) {
            cursor_ %= order_.size();
            const vec3i chunk = order_[cursor_++];
            if (grid.has_chunk(chunk)) {
                check_chunk_(grid, chunk, false);
            }
            ++visited;
            slice.done_one();
        }
        scan_credit_ -= static_cast<float32>(visited);
    }
    submit_pending_();
    note_frame_(started, true);
}

auto chunk_saver::note_frame_(
    std::chrono::steady_clock::time_point started, bool fresh
) -> void {
    const float32 spent =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    const std::scoped_lock lock{stats_mutex_};
    stats_.last_frame_ms = fresh ? spent : stats_.last_frame_ms + spent;
    stats_.max_frame_ms  = std::max(stats_.max_frame_ms, stats_.last_frame_ms);
}

auto chunk_saver::flush_chunk(
    const world_grid& grid, vec3i chunk
) -> void {
    const auto started = std::chrono::steady_clock::now();
    if (tracked_.contains(chunk) && grid.has_chunk(chunk)) {
        check_chunk_(grid, chunk, true);
    }
    forget(chunk);
    note_frame_(started, false);
}

auto chunk_saver::flush_all(
    const world_grid& grid
) -> void {
    for (const vec3i chunk : order_) {
        if (grid.has_chunk(chunk)) {
            check_chunk_(grid, chunk, true);
        }
    }
    submit_pending_();
}

auto chunk_saver::wait() -> void {
    jobs_.wait();
    release_finished_();
}

auto chunk_saver::stats() const -> chunk_saver_stats {
    chunk_saver_stats copy;
    {
        const std::scoped_lock lock{stats_mutex_};
        copy = stats_;
    }
    copy.queued  = queued_.load(std::memory_order_relaxed);
    copy.tracked = static_cast<uint32>(order_.size());
    uint32 dirty = 0;
    for (const auto& [chunk, entry] : tracked_) {
        dirty += entry.stored != entry.seen ? 1U : 0U;
    }
    copy.dirty = dirty;
    return copy;
}

auto chunk_saver::write_(
    tile_job& job
) -> void {
    const auto started = std::chrono::steady_clock::now();
    std::vector<std::pair<uint16, std::optional<::vw::content::encoded_chunk>>> encoded;
    encoded.reserve(job.chunks.size());
    uint64 failed = 0;
    finished_job outcome{.serial = job.serial, .tile = job.tile, .failed_slots = {}};
    for (auto& saved : job.chunks) {
        auto packed = encode_chunk({
            .voxels   = saved.voxels,
            .cover    = &saved.cover,
            .fixtures = saved.fixtures,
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

    uint64 saved_count  = 0;
    uint64 erased_count = 0;
    ::vw::content::tile_change change;
    for (auto& [slot, chunk] : encoded) {
        if (chunk) {
            change.put(slot, std::move(*chunk));
            ++saved_count;
        } else {
            change.erase(slot);
            ++erased_count;
        }
    }
    for (const auto& [column, tops] : job.tops) {
        if (auto packed = ::vw::content::encode_top_map(*tops)) {
            const vec2i local = column - (job.tile * ::vw::content::tile_chunks);
            change.put_tops(local.x, local.y, std::move(*packed));
        }
    }
    job.tops.clear();
    const auto written = store_->update_tile(job.tile, change);
    if (!written) {
        log::error(
            lc_saver,
            "tile {}.{} was not saved: {}",
            job.tile.x,
            job.tile.y,
            ::vw::content::describe(written.error())
        );
        ++failed;
        for (const auto& [slot, chunk] : encoded) {
            outcome.failed_slots.push_back(slot);
        }
    }
    const auto elapsed =
        std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
            .count();
    {
        const std::scoped_lock lock{stats_mutex_};
        stats_.failures += failed;
        if (written) {
            ++stats_.tiles_written;
            stats_.chunks_saved += saved_count;
            stats_.chunks_erased += erased_count;
        }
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
