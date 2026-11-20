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
    , executor_{&jobs}
    , generation_jobs_(jobs)
    , storage_(jobs.get_stats().workers) {}

mesh_pool::~mesh_pool() {
    stop_gen_threads();
}

auto mesh_pool::stop_gen_threads() -> void {
    generation_jobs_.close();
}

auto mesh_pool::wait_for_generation() -> void {
    generation_jobs_.wait();
}

auto mesh_pool::slot_of_(
    mesh_key key
) const -> uint32 {
    return key.model_index < slots_by_model_.size() ?
        slots_by_model_[key.model_index][key.level] :
        no_slot;
}

auto mesh_pool::live_slot_(
    mesh_key key, uint32 generation
) -> mesh_slot* {
    const uint32 at = slot_of_(key);
    if (at == no_slot) {
        return nullptr;
    }

    auto& slot = slots_[at];
    return slot.generation == generation ? &slot : nullptr;
}

auto mesh_pool::live_slot_(
    mesh_key key, uint32 generation
) const -> const mesh_slot* {
    const uint32 at = slot_of_(key);
    if (at == no_slot) {
        return nullptr;
    }

    const auto& slot = slots_[at];
    return slot.generation == generation ? &slot : nullptr;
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

auto mesh_pool::drop_pending_(
    uint32 slot_index
) -> void {
    if (slot_index >= slots_.size() || !slots_[slot_index].pending.valid()) {
        return;
    }

    slots_[slot_index].pending = {};
    std::erase(pending_slots_, slot_index);
}

auto mesh_pool::release_slot_(
    uint32 slot_index
) -> void {
    auto& slot = slots_[slot_index];
    if (!slot.live) {
        return;
    }

    drop_mesh_(slot);
    drop_pending_(slot_index);

    slots_by_model_[slot.key.model_index][slot.key.level] = no_slot;
    slot.live                                             = false;
    slot.key                                              = {};
    slot.model_ref                                        = {};
    slot.chunk_ref.reset();

    free_slots_.push_back(slot_index);
}

auto mesh_pool::retire_stale_(
    uint32 model_index, uint32 generation
) -> void {
    for (int32 level = 0; level < lod_level_count; ++level) {
        const uint32 at = slot_of_(mesh_key{model_index, static_cast<uint32>(level)});
        if (at == no_slot || slots_[at].generation == generation) {
            continue;
        }
        release_slot_(at);
    }
}

auto mesh_pool::acquire_slot_(
    mesh_key key, uint32 generation
) -> uint32 {
    retire_stale_(key.model_index, generation);

    if (const uint32 at = slot_of_(key); at != no_slot) {
        return at;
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

    auto& slot      = slots_[slot_index];
    slot.key        = key;
    slot.live       = true;
    slot.generation = generation;

    if (key.model_index >= slots_by_model_.size()) {
        std::array<uint32, lod_level_count> none{};
        none.fill(no_slot);
        slots_by_model_.resize(static_cast<std::size_t>(key.model_index) + 1, none);
    }
    slots_by_model_[key.model_index][key.level] = slot_index;
    return slot_index;
}

[[nodiscard]] auto mesh_pool::has(
    const vw::content::model_identity& identity, int32 lod_step
) const -> bool {
    const auto* slot = live_slot_(mesh_key_of(identity, lod_step), identity.generation);
    return slot != nullptr && slot->has_mesh;
}

[[nodiscard]] auto mesh_pool::is_pending(
    const vw::content::model_identity& identity, int32 lod_step
) const -> bool {
    const auto* slot = live_slot_(mesh_key_of(identity, lod_step), identity.generation);
    return slot != nullptr && slot->pending.valid();
}

auto mesh_pool::request_mesh(
    const vw::content::model_resource& model_ptr,
    const std::shared_ptr<vw::content::chunk_volume>& chunk_ptr,
    mesh_options opts
) -> bool {
    const vw::content::model_identity identity = model_ptr.identity();

    if (chunk_ptr != nullptr) {
        invalidate_boundary(identity, chunk_ptr->boundary_revision());
    }

    if (has(identity, opts.lod_step) || is_pending(identity, opts.lod_step)) {
        return true;
    }

    const auto slot_index =
        acquire_slot_(mesh_key_of(identity, opts.lod_step), identity.generation);

    auto& slot             = slots_[slot_index];
    slot.model_ref         = model_ptr.weak();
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
    auto task                = std::make_unique<mesh_generation_task>(
        model_ptr.snapshot(),
        live_boundary ? std::make_unique<const vw::content::model_boundary>(*live_boundary) :
                                       nullptr,
        opts
    );

    slot.pending = task->promise.get_future();
    pending_slots_.push_back(slot_index);

    const auto submitted =
        executor_->submit(generation_jobs_, [this, task = std::move(task)](uint32 worker) {
            generate_(*task, storage_[worker]);
        });
    if (!submitted) {
        drop_pending_(slot_index);
        return false;
    }
    return true;
}

[[nodiscard]] auto mesh_pool::get(
    const vw::content::model_identity& identity, int32 lod_step
) const -> const mesh* {
    const auto* slot = live_slot_(mesh_key_of(identity, lod_step), identity.generation);
    return slot != nullptr && slot->has_mesh ? &slot->data : nullptr;
}

auto mesh_pool::remove(
    const vw::content::model_identity& identity
) -> void {
    for (int32 level = 0; level < lod_level_count; ++level) {
        const uint32 at = slot_of_(mesh_key{identity.index, static_cast<uint32>(level)});
        if (at != no_slot) {
            release_slot_(at);
        }
    }
}

auto mesh_pool::evict(
    const vw::content::model_identity& identity, int32 lod_step
) -> void {
    if (auto* slot = live_slot_(mesh_key_of(identity, lod_step), identity.generation)) {
        drop_mesh_(*slot);
    }
}

auto mesh_pool::invalidate_boundary(
    const vw::content::model_identity& identity, uint64 revision
) -> void {
    for (int32 level = 0; level < lod_level_count; ++level) {
        const uint32 at = slot_of_(mesh_key{identity.index, static_cast<uint32>(level)});
        if (at != no_slot && slots_[at].generation == identity.generation &&
            slots_[at].boundary_revision != revision) {
            release_slot_(at);
        }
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

        if (!slot.live || !slot.model_ref.expired()) {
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

    for (std::size_t i = 0; i < pending_slots_.size() && completed < max_meshes;) {
        const auto index = pending_slots_[i];
        auto& slot       = slots_[index];

        const auto chunk = slot.chunk_ref.lock();
        if (chunk != nullptr && chunk->boundary_revision() != slot.boundary_revision) {
            release_slot_(index);
            continue;
        }

        const bool ready = slot.pending.valid() &&
            slot.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready;

        if (slot.pending.valid() && !ready) {
            ++i;
            continue;
        }

        if (ready) {
            auto data    = slot.pending.get();
            slot.pending = {};

            if (!slot.has_mesh) {
                ++held_;
            }
            slot.has_mesh = true;
            slot.data     = std::move(data);
            held_peak_    = std::max(held_peak_, held_);

            if (chunk != nullptr) {
                chunk->release_boundary();
            }

            ++completed;
        }

        pending_slots_[i] = pending_slots_.back();
        pending_slots_.pop_back();
    }
}

auto mesh_pool::get_pending_count() const -> uint32 {
    return static_cast<uint32>(pending_slots_.size());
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
        .voxels    = task.voxels.read(),
        .boundary  = task.boundary.get(),
        .materials = &catalog_->materials
    };

    try {
        const auto started = std::chrono::steady_clock::now();
        mesh data          = greedy_mesh_generator::generate_mesh_data(storage, source, task.opts);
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
