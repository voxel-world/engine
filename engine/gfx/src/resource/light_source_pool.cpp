module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import :vk;

namespace vw::gfx {
namespace {

constexpr int32 chunk_voxels = occupancy_clipmap_layout::chunk_voxels;

static_assert(chunk_voxels == emitter_chunk_side);

constexpr std::array<int32, emitter_level_count - 1> level_reach_chunks{1, 2, 4};

auto window_cell(
    int32 index
) -> vec3i {
    constexpr int32 side = light_window_chunks;
    return {index % side, (index / side) % side, index / (side * side)};
}

auto to_float(
    vec3i value
) -> vec3f {
    return {
        static_cast<float32>(value.x), static_cast<float32>(value.y), static_cast<float32>(value.z)
    };
}

}  // namespace

auto light_source_of(
    const emitter_cluster& cluster, vec3i chunk, uint8 falloff
) -> gpu_light_source {
    const vec3f base = to_float(chunk * chunk_voxels);
    return {
        .low      = base + to_float(cluster.low),
        .kind     = light_source_kind::cluster,
        .high     = base + to_float(cluster.high),
        .reach    = static_cast<float32>(cluster.brightest) / static_cast<float32>(falloff),
        .centre   = base + cluster.emission_point(),
        .power    = cluster.power,
        .radiance = {},
        .voxels   = cluster.voxels,
    };
}

auto light_source_reach(
    const gpu_light_source& source
) -> float32 {
    return source.reach + (math::length(source.high - source.low) * 0.5F);
}

auto light_source_centre(
    const gpu_light_source& source
) -> vec3f {
    return (source.low + source.high) * 0.5F;
}

auto emitter_level_for(
    int32 chunk_distance
) -> uint32 {
    for (uint32 level = 0; level < level_reach_chunks.size(); ++level) {
        if (chunk_distance <= level_reach_chunks[level]) {
            return level;
        }
    }
    return emitter_level_count - 1;
}

auto light_range_allocator::capacity_for(
    uint32 count
) -> uint32 {
    return std::bit_ceil(std::max(count, 2U));
}

auto light_range_allocator::class_of_(
    uint32 capacity
) -> uint32 {
    return static_cast<uint32>(std::countr_zero(capacity)) - 1U;
}

auto light_range_allocator::take(
    uint32 count
) -> light_range {
    if (count == 0) {
        return {};
    }

    const uint32 capacity = capacity_for(count);
    auto& spare           = free_[class_of_(capacity)];
    if (!spare.empty()) {
        const uint32 offset = spare.back();
        spare.pop_back();
        return {.offset = offset, .capacity = capacity};
    }

    const uint32 offset = span_;
    span_ += capacity;
    return {.offset = offset, .capacity = capacity};
}

auto light_range_allocator::give_back(
    light_range range
) -> void {
    if (range.capacity == 0) {
        return;
    }
    free_[class_of_(range.capacity)].push_back(range.offset);
}

light_source_pool::light_source_pool(
    vulkan_context& context,
    deletion_queue& deletion,
    vw::task_executor& jobs,
    const voxel_catalog& voxels,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout set_layout
)
    : context_{&context}
    , deletion_{&deletion}
    , voxels_{&voxels}
    , descriptor_pool_{descriptor_pool}
    , jobs_(jobs, [this](uint32, build_job& job) { build_(job); }) {
    const std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, set_layout);
    const auto sets = vk_must(
        context_->get_device().allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate light source sets"
    );

    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        sets_[frame]    = sets[frame];
        staging_[frame] = std::make_unique<buffer>(
            context,
            staged_records * sizeof(gpu_light_source),
            vk::BufferUsageFlagBits::eTransferSrc,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
        staged_[frame] = static_cast<gpu_light_source*>(staging_[frame]->map());
    }

    grow_(first_capacity);
}

light_source_pool::~light_source_pool() {
    stop();
    if (descriptor_pool_) {
        static_cast<void>(context_->get_device().freeDescriptorSets(descriptor_pool_, sets_));
    }
}

auto light_source_pool::stop() -> void {
    jobs_.close();
    pending_.clear();
    for (auto& [key, slot] : slots_) {
        slot.building = false;
    }
}

auto light_source_pool::wait() -> void {
    jobs_.wait();
}

auto light_source_pool::key_of_(
    vec3i chunk
) -> uint64 {
    constexpr uint64 mask = (uint64{1} << 21U) - 1U;
    return (static_cast<uint64>(chunk.x) & mask) | ((static_cast<uint64>(chunk.y) & mask) << 21U) |
        ((static_cast<uint64>(chunk.z) & mask) << 42U);
}

auto light_source_pool::chunk_of_(
    uint64 key
) -> vec3i {
    return {
        static_cast<int32>(static_cast<int64>(key << 43U) >> 43U),
        static_cast<int32>(static_cast<int64>(key << 22U) >> 43U),
        static_cast<int32>(static_cast<int64>(key << 1U) >> 43U),
    };
}

auto light_source_pool::in_window_(
    vec3i chunk
) const -> bool {
    return placed_ && occupancy_window_holds(chunk, origin_, 0);
}

auto light_source_pool::level_of_(
    vec3i chunk
) const -> uint32 {
    const vec3i apart = chunk - eye_chunk_;
    return emitter_level_for(std::max({std::abs(apart.x), std::abs(apart.y), std::abs(apart.z)}));
}

auto light_source_pool::build_(
    build_job& job
) -> void {
    emitter_neighbours beside{};
    if (job.boundary != nullptr) {
        for (const spatial::cube::face face : spatial::cube::faces) {
            if ((job.boundary->valid & spatial::cube::face_mask(face)) != 0) {
                beside[face] = &job.boundary->faces[face];
            }
        }
    }

    emitter_page_mask pages;
    std::shared_ptr<emitter_tree> tree;
    if (job.previous == nullptr) {
        pages.set();
        tree = std::make_shared<emitter_tree>();
    } else {
        pages = emitter_changed_pages(job.basis, job.voxels);
        if (job.bordered) {
            pages |= emitter_border_pages();
        }
        tree = std::make_shared<emitter_tree>(*job.previous);
    }
    const uint32 scanned = tree->rebuild(job.voxels, voxels_->materials.emission(), beside, pages);

    shared_tree kept = tree->empty() ? nullptr : shared_tree{std::move(tree)};
    job.promise.set_value({std::move(kept), scanned});
}

auto light_source_pool::update(
    world_type& world, vec3i centre_voxel, std::span<const packed_change> changes
) -> void {
    const ecs::world_grid* grid = world.system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }

    const vec3i origin = occupancy_window_origin(centre_voxel, 0);
    if (!placed_ || origin != origin_) {
        move_window_(*grid, origin);
    }

    for (const packed_change& packed : changes) {
        const ecs::occupancy_change& change = packed.change;
        if (change.whole_column) {
            for (int32 y = origin_.y; y < origin_.y + light_window_chunks; ++y) {
                note_(*grid, {change.chunk.x, y, change.chunk.z});
            }
            continue;
        }

        note_(*grid, change.chunk);
        for (const spatial::cube::face face : spatial::cube::faces) {
            note_(*grid, change.chunk + spatial::cube::normal_offset(face));
        }
    }

    const vec3i eye_chunk = occupancy_chunk_of(centre_voxel);
    if (!focused_ || eye_chunk != eye_chunk_) {
        refocus_(eye_chunk);
    }

    sweep_(*grid);
    collect_builds_(*grid);
    start_builds_(*grid);
    gather_dynamic_(world, *grid);

    stats_.span     = ranges_.span();
    stats_.chunks   = static_cast<uint32>(slots_.size());
    stats_.building = static_cast<uint32>(pending_.size());
    stats_.waiting  = static_cast<uint32>(waiting_.size());
}

auto light_source_pool::move_window_(
    const ecs::world_grid& grid, vec3i origin
) -> void {
    origin_ = origin;
    placed_ = true;

    for (auto it = slots_.begin(); it != slots_.end();) {
        if (!in_window_(chunk_of_(it->first)) && !it->second.building) {
            release_(it->second);
            it = slots_.erase(it);
        } else {
            ++it;
        }
    }

    constexpr int32 cells = light_window_chunks * light_window_chunks * light_window_chunks;
    for (int32 index = 0; index < cells; ++index) {
        note_(grid, origin_ + window_cell(index));
    }
}

auto light_source_pool::note_(
    const ecs::world_grid& grid, vec3i chunk
) -> void {
    if (!in_window_(chunk)) {
        return;
    }

    const ecs::chunk* held = grid.find_chunk(chunk);
    const auto found       = slots_.find(key_of_(chunk));

    if (held == nullptr) {
        if (found != slots_.end() && !found->second.building) {
            release_(found->second);
            slots_.erase(found);
        }
        return;
    }

    chunk_slot& slot = found != slots_.end() ? found->second : slots_[key_of_(chunk)];
    if (slot.queued || slot.building) {
        return;
    }

    const auto view       = held->get_model().read();
    const uint64 revision = view ? view->revision() : 0;
    const auto& volume    = held->get_volume();
    const uint64 boundary = volume ? volume->boundary_revision() : 0;
    if (slot.built && slot.revision == revision && slot.boundary == boundary) {
        return;
    }

    slot.queued = true;
    waiting_.push_back(chunk);
}

auto light_source_pool::sweep_(
    const ecs::world_grid& grid
) -> void {
    constexpr int32 cells = light_window_chunks * light_window_chunks * light_window_chunks;
    for (uint32 step = 0; step < checks_per_frame; ++step) {
        note_(grid, origin_ + window_cell(sweep_cursor_));
        sweep_cursor_ = (sweep_cursor_ + 1) % cells;
    }
}

auto light_source_pool::start_builds_(
    const ecs::world_grid& grid
) -> void {
    while (!waiting_.empty() && pending_.size() < builds_in_flight) {
        const vec3i chunk = waiting_.front();
        waiting_.pop_front();

        const auto found = slots_.find(key_of_(chunk));
        if (found == slots_.end()) {
            continue;
        }
        chunk_slot& slot = found->second;
        slot.queued      = false;

        const ecs::chunk* held = grid.find_chunk(chunk);
        if (held == nullptr || !in_window_(chunk)) {
            continue;
        }

        auto snapshot = held->get_model().snapshot();
        if (!snapshot) {
            continue;
        }

        const auto& volume = held->get_volume();

        build_job job;
        job.voxels   = snapshot->read();
        job.boundary = volume ? volume->share_boundary() : nullptr;

        const uint64 boundary = volume ? volume->boundary_revision() : 0;
        if (slot.built && slot.basis.has_value()) {
            job.previous = slot.tree;
            job.basis    = slot.basis->read();
            job.bordered = boundary != slot.boundary;
        }

        pending_build pending;
        pending.chunk    = chunk;
        pending.revision = job.voxels.revision();
        pending.boundary = boundary;
        pending.result   = job.promise.get_future();
        pending.snapshot = std::move(*snapshot);

        if (!jobs_.submit(std::move(job))) {
            continue;
        }

        slot.building = true;
        pending_.push_back(std::move(pending));
    }
}

auto light_source_pool::collect_builds_(
    const ecs::world_grid& grid
) -> void {
    for (std::size_t index = 0; index < pending_.size();) {
        pending_build& pending = pending_[index];
        if (pending.result.wait_for(std::chrono::seconds{0}) != std::future_status::ready) {
            ++index;
            continue;
        }

        auto [tree, scanned] = pending.result.get();
        const auto found     = slots_.find(key_of_(pending.chunk));
        if (found != slots_.end()) {
            chunk_slot& slot = found->second;
            slot.building    = false;
            if (in_window_(pending.chunk)) {
                slot.revision = pending.revision;
                slot.boundary = pending.boundary;
                slot.built    = true;
                slot.tree     = std::move(tree);
                slot.basis.reset();
                if (slot.tree != nullptr) {
                    slot.basis = std::move(pending.snapshot);
                }
                show_(pending.chunk, slot);
                ++stats_.built;
                stats_.pages_scanned += scanned;
                note_(grid, pending.chunk);
            } else {
                release_(slot);
                slots_.erase(found);
            }
        }

        if (index + 1 != pending_.size()) {
            pending_[index] = std::move(pending_.back());
        }
        pending_.pop_back();
    }
}

auto light_source_pool::refocus_(
    vec3i eye_chunk
) -> void {
    eye_chunk_ = eye_chunk;
    focused_   = true;
    for (auto& [key, slot] : slots_) {
        if (slot.built && slot.tree != nullptr) {
            const vec3i chunk = chunk_of_(key);
            if (level_of_(chunk) != slot.level) {
                show_(chunk, slot);
            }
        }
    }
}

auto light_source_pool::show_(
    vec3i chunk, chunk_slot& slot
) -> void {
    forget_(slot);

    slot.level         = level_of_(chunk);
    const uint32 count = slot.tree != nullptr ? slot.tree->count(slot.level) : 0;
    if (count == 0 || light_range_allocator::capacity_for(count) != slot.range.capacity) {
        free_range_(slot);
        slot.range = ranges_.take(count);
        if (ranges_.span() > static_cast<uint32>(mirror_.size())) {
            grow_(ranges_.span());
        }
    }

    uint32 written = 0;
    if (slot.tree != nullptr) {
        for (const emitter_cluster& cluster : slot.tree->level(slot.level)) {
            if (!cluster.empty()) {
                write_(
                    slot.range.offset + written,
                    light_source_of(cluster, chunk, ecs::light_column::block_falloff)
                );
                ++written;
            }
        }
    }
    for (uint32 index = written; index < slot.range.capacity; ++index) {
        write_(slot.range.offset + index, gpu_light_source{});
    }

    slot.count = count;
    if (count > 0) {
        stats_.clusters += count;
        ++stats_.lit_chunks;
        ++stats_.chunks_at_level[slot.level];
    }
}

auto light_source_pool::forget_(
    chunk_slot& slot
) -> void {
    if (slot.count > 0) {
        stats_.clusters -= slot.count;
        --stats_.lit_chunks;
        --stats_.chunks_at_level[slot.level];
    }
    slot.count = 0;
}

auto light_source_pool::free_range_(
    chunk_slot& slot
) -> void {
    for (uint32 index = 0; index < slot.range.capacity; ++index) {
        write_(slot.range.offset + index, gpu_light_source{});
    }
    ranges_.give_back(slot.range);
    slot.range = {};
}

auto light_source_pool::release_(
    chunk_slot& slot
) -> void {
    forget_(slot);
    free_range_(slot);
    slot.tree.reset();
    slot.basis.reset();
}

auto light_source_pool::write_(
    uint32 index, const gpu_light_source& source
) -> void {
    if (mirror_[index] == source) {
        return;
    }
    mirror_[index] = source;
    if (dirty_mark_[index] == 0) {
        dirty_mark_[index] = 1;
        dirty_.push_back(index);
    }
}

auto light_source_pool::gather_dynamic_(
    world_type& world, const ecs::world_grid& grid
) -> void {
    const float32 per_unit = 1.0F / static_cast<float32>(grid.world_units_per_voxel());
    uint32 used            = 0;

    world.for_each<ecs::light_component, ecs::transform_component>(
        [&](ecs::entity ent, const ecs::light_component& light, const ecs::transform_component&) {
            if (used >= dynamic_capacity) {
                return;
            }
            const vec3f at = ecs::shown_position_of(world, ent) * per_unit;
            write_(
                used,
                gpu_light_source{
                    .low      = at,
                    .kind     = light_source_kind::point,
                    .high     = at,
                    .reach    = light.range * per_unit,
                    .centre   = at,
                    .power    = light.intensity,
                    .radiance = light.color * light.intensity,
                    .voxels   = 1,
                }
            );
            ++used;
        }
    );

    for (uint32 index = used; index < dynamic_used_; ++index) {
        write_(index, gpu_light_source{});
    }
    dynamic_used_         = used;
    stats_.dynamic_lights = used;
}

auto light_source_pool::grow_(
    uint32 needed
) -> void {
    const auto old_capacity = static_cast<uint32>(mirror_.size());
    const uint32 capacity   = std::bit_ceil(std::max(needed, first_capacity));
    if (capacity <= old_capacity) {
        return;
    }

    mirror_.resize(capacity);
    dirty_mark_.resize(capacity, 0);
    for (uint32 index = old_capacity; index < capacity; ++index) {
        dirty_mark_[index] = 1;
        dirty_.push_back(index);
    }

    auto fresh = std::make_unique<device_storage_buffer>(
        *context_, vk::DeviceSize{capacity} * sizeof(gpu_light_source)
    );
    if (records_ != nullptr) {
        if (moved_from_ == nullptr) {
            moved_from_  = std::move(records_);
            moved_count_ = old_capacity;
        } else {
            deletion_->retire(std::move(records_));
        }
    }
    records_        = std::move(fresh);
    stats_.capacity = capacity;
}

auto light_source_pool::record_uploads(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    constexpr vk::PipelineStageFlags readers =
        vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eFragmentShader;

    cmd.pipelineBarrier(
        readers,
        vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderRead,
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        },
        nullptr,
        nullptr
    );

    if (moved_from_ != nullptr) {
        cmd.copyBuffer(
            moved_from_->get_buffer(),
            records_->get_buffer(),
            vk::BufferCopy{.size = vk::DeviceSize{moved_count_} * sizeof(gpu_light_source)}
        );
        cmd.pipelineBarrier(
            vk::PipelineStageFlagBits::eTransfer,
            vk::PipelineStageFlagBits::eTransfer,
            {},
            vk::MemoryBarrier{
                .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
            },
            nullptr,
            nullptr
        );
        deletion_->retire(std::move(moved_from_));
        moved_count_ = 0;
    }

    std::ranges::sort(dirty_);

    std::vector<vk::BufferCopy> copies;
    uint32 staged     = 0;
    std::size_t taken = 0;
    for (; taken < dirty_.size() && staged < staged_records; ++taken) {
        const uint32 index     = dirty_[taken];
        staged_[frame][staged] = mirror_[index];
        dirty_mark_[index]     = 0;

        const vk::DeviceSize from = vk::DeviceSize{staged} * sizeof(gpu_light_source);
        const vk::DeviceSize to   = vk::DeviceSize{index} * sizeof(gpu_light_source);
        if (!copies.empty() && copies.back().srcOffset + copies.back().size == from &&
            copies.back().dstOffset + copies.back().size == to) {
            copies.back().size += sizeof(gpu_light_source);
        } else {
            copies.push_back(
                {.srcOffset = from, .dstOffset = to, .size = sizeof(gpu_light_source)}
            );
        }
        ++staged;
    }
    dirty_.erase(dirty_.begin(), dirty_.begin() + static_cast<std::ptrdiff_t>(taken));
    stats_.uploaded = staged;

    if (!copies.empty()) {
        cmd.copyBuffer(staging_[frame]->get_buffer(), records_->get_buffer(), copies);
    }

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        readers,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );

    if (bound_[frame] != records_->get_buffer()) {
        bound_[frame] = records_->get_buffer();
        const vk::DescriptorBufferInfo info{
            .buffer = bound_[frame],
            .offset = 0,
            .range  = vk::WholeSize,
        };
        context_->get_device().updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = 0,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = &info,
            },
            nullptr
        );
    }
}

}  // namespace vw::gfx
