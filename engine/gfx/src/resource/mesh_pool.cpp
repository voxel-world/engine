module vw.gfx;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;

namespace vw::gfx {

mesh_pool::mesh_pool(
    const voxel_catalog& catalog, vw::task_executor& jobs
)
    : catalog_{&catalog}
    , generation_jobs_(
          jobs,
          [this](uint32 worker, mesh_generation_task& task) { generate_(task, storage_[worker]); }
      )
    , storage_(jobs.get_stats().workers) {}

mesh_pool::~mesh_pool() {
    stop_gen_threads();
}

auto mesh_pool::stop_gen_threads() -> void {
    generation_jobs_.close();
    for (const auto& pending : pending_) {
        if (pending.slot != no_slot) {
            slots_[pending.slot].pending = no_slot;
        }
    }
    pending_.clear();
    pending_count_ = 0;
}

auto mesh_pool::wait_for_generation() -> void {
    generation_jobs_.wait();
}

auto mesh_pool::bucket_of_(
    vw::content::model_id id
) const -> std::size_t {
    return std::hash<vw::content::model_id>{}(id) & (buckets_.size() - 1);
}

auto mesh_pool::slot_of_(
    mesh_version version, int32 step
) const -> uint32 {
    if (buckets_.empty())
        return no_slot;
    const auto level = lod_level_of(step);
    for (auto at = buckets_[bucket_of_(version.id)]; at != no_slot; at = slots_[at].next) {
        const auto& slot = slots_[at];
        if (slot.version == version && slot.level == level)
            return at;
    }
    return no_slot;
}

auto mesh_pool::grow_index_() -> void {
    buckets_.assign(std::max(std::size_t{16}, buckets_.size() * 2), no_slot);
    for (uint32 at = 0; at < slots_.size(); ++at) {
        auto& slot = slots_[at];
        if (slot.live) {
            auto& first = buckets_[bucket_of_(slot.version.id)];
            slot.next   = std::exchange(first, at);
        }
    }
}
auto mesh_pool::drop_mesh_(
    mesh_slot& slot
) -> void {
    if (!slot.has_mesh) {
        return;
    }

    slot.has_mesh = false;
    slot.data     = mesh{};
    --held_;
}

auto mesh_pool::detach_pending_(
    mesh_slot& slot
) -> void {
    if (slot.pending != no_slot) {
        pending_[slot.pending].slot = no_slot;
        slot.pending                = no_slot;
        --pending_count_;
    }
}

auto mesh_pool::release_pending_(
    uint32 pending_index
) -> void {
    const auto slot = pending_[pending_index].slot;
    if (slot != no_slot) {
        detach_pending_(slots_[slot]);
    }
    if (pending_index != pending_.size() - 1) {
        pending_[pending_index] = std::move(pending_.back());
        const auto moved_slot   = pending_[pending_index].slot;
        if (moved_slot != no_slot) {
            slots_[moved_slot].pending = pending_index;
        }
    }
    pending_.pop_back();
}

auto mesh_pool::release_slot_(
    uint32 slot_index
) -> void {
    auto& slot = slots_[slot_index];
    if (!slot.live) {
        return;
    }

    drop_mesh_(slot);
    detach_pending_(slot);

    auto* entry = &buckets_[bucket_of_(slot.version.id)];
    while (*entry != slot_index)
        entry = &slots_[*entry].next;
    *entry       = slot.next;
    slot.live    = false;
    slot.version = {};
    slot.model   = {};
    slot.chunk_ref.reset();

    free_slots_.push_back(slot_index);
}

auto mesh_pool::acquire_slot_(
    mesh_version version, int32 step
) -> uint32 {
    if (slots_.size() - free_slots_.size() >= buckets_.size())
        grow_index_();
    const auto bucket = bucket_of_(version.id);
    const auto level  = lod_level_of(step);
    for (auto at = buckets_[bucket]; at != no_slot;) {
        const auto& slot = slots_[at];
        const auto next  = slot.next;
        if (slot.version.id == version.id) {
            if (slot.version.revision != version.revision)
                release_slot_(at);
            else if (slot.level == level)
                return at;
        }
        at = next;
    }
    uint32 slot_index = 0;
    if (!free_slots_.empty()) {
        slot_index = free_slots_.back();
        free_slots_.pop_back();
        slots_[slot_index] = mesh_slot{};
    } else {
        slot_index = static_cast<uint32>(slots_.size());
        slots_.emplace_back();
    }

    auto& slot   = slots_[slot_index];
    slot.version = version;
    slot.live    = true;
    slot.level   = level;
    slot.next    = std::exchange(buckets_[bucket], slot_index);
    return slot_index;
}

[[nodiscard]] auto mesh_pool::has(
    mesh_version version, int32 lod_step
) const -> bool {
    const auto at = slot_of_(version, lod_step);
    return at != no_slot && slots_[at].has_mesh;
}

[[nodiscard]] auto mesh_pool::is_pending(
    mesh_version version, int32 lod_step
) const -> bool {
    const auto at = slot_of_(version, lod_step);
    return at != no_slot && slots_[at].pending != no_slot;
}

auto mesh_pool::request_mesh(
    vw::content::model model,
    const std::shared_ptr<vw::content::chunk_volume>& chunk_ptr,
    mesh_options opts
) -> bool {
    const auto version = mesh_version::of(model, chunk_ptr.get());
    if (version.revision == 0)
        return false;
    if (chunk_ptr)
        invalidate_boundary(version, chunk_ptr->boundary_revision());
    const auto existing = slot_of_(version, opts.lod_step);
    if (existing != no_slot && (slots_[existing].has_mesh || slots_[existing].pending != no_slot))
        return true;
    pending_mesh pending;
    if (chunk_ptr && chunk_ptr->stationary_snapshot()) {
        pending.stationary = chunk_ptr->stationary_snapshot();
    } else {
        auto snapshot = model.snapshot();
        if (!snapshot)
            return false;
        pending.snapshot = std::move(*snapshot);
    }
    const auto voxels = pending.stationary ? pending.stationary->read() : pending.snapshot.read();
    const auto slot_index  = acquire_slot_(version, opts.lod_step);
    auto& slot             = slots_[slot_index];
    slot.model             = model;
    slot.chunk_ref         = chunk_ptr;
    slot.boundary_revision = chunk_ptr ? chunk_ptr->boundary_revision() : 0;

    if (chunk_ptr != nullptr) {
        std::scoped_lock lock(stats_mutex_);
        bool whole = true;
        for (const spatial::cube::face face : spatial::cube::faces) {
            if (!chunk_ptr->has_boundary_slice(face)) {
                ++missing_faces_[static_cast<std::size_t>(face)];
                whole = false;
            }
        }
        if (chunk_ptr->share_boundary() == nullptr) {
            ++blind_requests_;
        } else if (!whole) {
            ++partial_requests_;
        }
    }

    const auto live_boundary = chunk_ptr ? chunk_ptr->share_boundary() : nullptr;
    mesh_generation_task task;
    task.voxels  = voxels;
    task.terrain = chunk_ptr != nullptr;
    if (live_boundary) {
        task.boundary = std::make_unique<const vw::content::model_boundary>(*live_boundary);
    }
    task.opts = opts;

    pending.slot             = slot_index;
    pending.result           = task.promise.get_future();
    const auto pending_index = static_cast<uint32>(pending_.size());
    pending_.push_back(std::move(pending));
    slot.pending = pending_index;
    ++pending_count_;

    if (!generation_jobs_.submit(std::move(task))) {
        release_pending_(pending_index);
        return false;
    }
    return true;
}

[[nodiscard]] auto mesh_pool::get(
    mesh_version version, int32 lod_step
) const -> const mesh* {
    const auto at = slot_of_(version, lod_step);
    return at != no_slot && slots_[at].has_mesh ? &slots_[at].data : nullptr;
}

auto mesh_pool::remove(
    mesh_version version
) -> void {
    for (int32 level = 0; level < lod_level_count; ++level) {
        const uint32 at = slot_of_(version, lod_step_of(level));
        if (at != no_slot) {
            release_slot_(at);
        }
    }
}

auto mesh_pool::evict(
    mesh_version version, int32 lod_step
) -> void {
    if (const auto at = slot_of_(version, lod_step); at != no_slot) {
        drop_mesh_(slots_[at]);
    }
}

auto mesh_pool::invalidate_boundary(
    mesh_version version, uint64 revision
) -> void {
    if (buckets_.empty())
        return;
    for (auto at = buckets_[bucket_of_(version.id)]; at != no_slot;) {
        const auto& slot = slots_[at];
        const auto next  = slot.next;
        if (slot.version == version && slot.boundary_revision != revision)
            release_slot_(at);
        at = next;
    }
}

auto mesh_pool::sweep_orphaned_() -> void {
    if (slots_.empty()) {
        sweep_cursor_ = 0;
        return;
    }

    if (sweep_cursor_ >= slots_.size()) {
        sweep_cursor_ = 0;
    }

    const auto limit  = std::min(slots_.size(), sweep_cursor_ + sweep_slots_per_frame_);
    std::size_t freed = 0;

    while (sweep_cursor_ < limit && freed < sweep_orphans_per_frame_) {
        const auto index = static_cast<uint32>(sweep_cursor_);
        auto& slot       = slots_[sweep_cursor_];
        ++sweep_cursor_;

        if (!slot.live || slot.model.valid()) {
            continue;
        }

        release_slot_(index);
        ++freed;
    }
}

auto mesh_pool::process_completed(
    uint32 max_meshes
) -> void {
    sweep_orphaned_();

    uint32 completed = 0;
    for (uint32 i = 0; i < pending_.size();) {
        auto& pending = pending_[i];
        if (pending.slot != no_slot && completed == max_meshes) {
            ++i;
            continue;
        }
        if (pending.result.wait_for(std::chrono::seconds{0}) != std::future_status::ready) {
            ++i;
            continue;
        }

        const auto index = pending.slot;
        if (index == no_slot) {
            release_pending_(i);
            continue;
        }

        auto& slot       = slots_[index];
        const auto chunk = slot.chunk_ref.lock();
        if (mesh_version::of(slot.model, chunk.get()) != slot.version ||
            (chunk && chunk->boundary_revision() != slot.boundary_revision)) {
            release_slot_(index);
            release_pending_(i);
            continue;
        }

        auto result = std::move(pending.result);
        release_pending_(i);
        auto data              = result.get();
        data.boundary_revision = slot.boundary_revision;
        if (!slot.has_mesh) {
            ++held_;
        }
        slot.has_mesh = true;
        slot.data     = std::move(data);
        held_peak_    = std::max(held_peak_, held_);

        if (chunk) {
            chunk->release_boundary();
        }
        ++completed;
    }
}

auto mesh_pool::get_pending_count() const -> uint32 {
    return pending_count_;
}

auto mesh_pool::record_chunk_(
    uint64 elapsed_ns, uint64 quads
) -> void {
    std::scoped_lock lock(stats_mutex_);
    gen_latency_.record(elapsed_ns);
    gen_quads_ += quads;
}

auto mesh_pool::get_gen_stats() const -> mesh_gen_stats {
    mesh_gen_stats out{};

    {
        std::scoped_lock lock(stats_mutex_);
        const auto summary = gen_latency_.summarize();

        out.chunks   = summary.count;
        out.quads    = gen_quads_;
        out.total_ms = summary.total_ms;
        out.mean_us  = summary.mean_us;
        out.p50_us   = summary.p50_us;
        out.p99_us   = summary.p99_us;
        out.max_us   = summary.max_us;
        out.blind    = blind_requests_;
        out.partial  = partial_requests_;
        out.missing  = missing_faces_;
    }

    const auto jobs = generation_jobs_.get_stats();
    out.queue_depth = jobs.queued;
    out.queue_peak  = jobs.peak;
    out.held        = held_;
    out.held_peak   = held_peak_;

    return out;
}

auto mesh_pool::generate_(
    mesh_generation_task& task, mesh_generation_storage& storage
) -> void {
    const mesh_source source{
        .voxels    = task.voxels,
        .boundary  = task.boundary.get(),
        .materials = &catalog_->materials,
        .terrain   = task.terrain
    };

    try {
        const auto started = std::chrono::steady_clock::now();
        mesh data          = greedy_mesh_generator::generate_mesh_data(storage, source, task.opts);
        const auto& simulated = catalog_->materials.simulated();
        if (task.terrain && data.lod_step != 1 &&
            std::ranges::any_of(data.quads, [&](const quad& face) {
                return simulated[face.data0 >> quad::material_shift];
            })) {
            auto occupied = std::make_shared<vw::content::voxel_occupancy>();
            if (vw::content::build_rows_of(task.voxels, *occupied, simulated)) {
                data.simulated = std::move(occupied);
            }
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - started
        );
        record_chunk_(static_cast<uint64>(elapsed.count()), data.quads.size());

        task.promise.set_value(std::move(data));
    } catch (const std::exception&) {
        task.promise.set_exception(std::current_exception());
    }
}

}  // namespace vw::gfx
