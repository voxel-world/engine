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
constexpr float32 full_level = 15.0F;

auto tint_of(
    color clr, const light_source_look& look
) -> vec3f {
    const vec3f shown       = palette_color_of(clr);
    const float32 brightest = std::max({shown.x, shown.y, shown.z});
    if (brightest <= 0.0F) {
        return look.lamp_colour;
    }

    const vec3f hue = shown * (1.0F / brightest);
    return (look.lamp_colour * (1.0F - look.tint_saturation)) + (hue * look.tint_saturation);
}

auto window_cell(
    int32 index
) -> vec3i {
    constexpr int32 side = light_window_chunks;
    return {index % side, (index / side) % side, index / (side * side)};
}

}  // namespace

auto light_source_of(
    const ::vw::content::area_light& light,
    vec3i chunk,
    const color_catalog& colors,
    const light_source_look& look
) -> gpu_light_source {
    const vec3i low{
        (chunk.x * chunk_voxels) + light.low.x,
        (chunk.y * chunk_voxels) + light.low.y,
        (chunk.z * chunk_voxels) + light.low.z,
    };
    const float32 level  = static_cast<float32>(light.level) / full_level;
    const vec3f radiance = tint_of(colors.get(light.color).value, look) * (look.intensity * level);

    return {
        .low =
            vec3f{
                static_cast<float32>(low.x),
                static_cast<float32>(low.y),
                static_cast<float32>(low.z)
            },
        .shape    = pack_light_shape(light.size, light.open_faces, light_source_kind::box),
        .radiance = radiance,
        .reach    = static_cast<float32>(light.level) * look.reach_per_level,
    };
}

auto light_source_reach(
    const gpu_light_source& source
) -> float32 {
    if (light_shape_kind(source.shape) == light_source_kind::point) {
        return source.reach;
    }
    const vec3i size = light_shape_size(source.shape);
    const vec3f half{
        static_cast<float32>(size.x) * 0.5F,
        static_cast<float32>(size.y) * 0.5F,
        static_cast<float32>(size.z) * 0.5F,
    };
    return source.reach + math::length(half);
}

auto light_source_centre(
    const gpu_light_source& source
) -> vec3f {
    if (light_shape_kind(source.shape) == light_source_kind::point) {
        return source.low;
    }
    const vec3i size = light_shape_size(source.shape);
    return source.low +
        vec3f{
            static_cast<float32>(size.x) * 0.5F,
            static_cast<float32>(size.y) * 0.5F,
            static_cast<float32>(size.z) * 0.5F,
        };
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
    , surfaces_(jobs.get_stats().workers)
    , jobs_(jobs, [this](uint32 worker, build_job& job) { build_(worker, job); }) {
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

auto light_source_pool::in_window_(
    vec3i chunk
) const -> bool {
    return placed_ && occupancy_window_holds(chunk, origin_, 0);
}

auto light_source_pool::build_(
    uint32 worker, build_job& job
) -> void {
    vw::content::emitter_surface& surface = surfaces_[worker];

    vw::content::emitter_surface::neighbour_faces beside{};
    if (job.boundary != nullptr) {
        for (const spatial::cube::face face : spatial::cube::faces) {
            if ((job.boundary->valid & spatial::cube::face_mask(face)) != 0) {
                beside[face] = &job.boundary->faces[face];
            }
        }
    }

    surface.from_voxels(job.voxels, voxels_->materials.emission(), beside);

    built_lights lights;
    static_cast<void>(
        vw::content::merge_area_lights(surface, vw::content::area_light_limit, lights)
    );
    surface.clear();
    job.promise.set_value(std::move(lights));
}

auto light_source_pool::update(
    world_type& world,
    vec3i centre_voxel,
    std::span<const packed_change> changes,
    const light_source_look& look
) -> void {
    const ecs::world_grid* grid = world.system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }

    if (look != look_) {
        look_ = look;
        for (auto& [key, slot] : slots_) {
            slot.built = false;
        }
        sweep_cursor_ = 0;
        placed_       = false;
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

    sweep_(*grid);
    collect_builds_(*grid, look);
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
        const uint64 key = it->first;
        const vec3i chunk{
            static_cast<int32>(static_cast<int64>(key << 43U) >> 43U),
            static_cast<int32>(static_cast<int64>(key << 22U) >> 43U),
            static_cast<int32>(static_cast<int64>(key << 1U) >> 43U),
        };
        if (!in_window_(chunk) && !it->second.building) {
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

        pending_build pending;
        pending.chunk    = chunk;
        pending.revision = job.voxels.revision();
        pending.boundary = volume ? volume->boundary_revision() : 0;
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
    const ecs::world_grid& grid, const light_source_look& look
) -> void {
    for (std::size_t index = 0; index < pending_.size();) {
        pending_build& pending = pending_[index];
        if (pending.result.wait_for(std::chrono::seconds{0}) != std::future_status::ready) {
            ++index;
            continue;
        }

        const built_lights lights = pending.result.get();
        const auto found          = slots_.find(key_of_(pending.chunk));
        if (found != slots_.end()) {
            chunk_slot& slot = found->second;
            slot.building    = false;
            if (in_window_(pending.chunk)) {
                slot.revision = pending.revision;
                slot.boundary = pending.boundary;
                slot.built    = true;
                place_(pending.chunk, slot, lights, look);
                ++stats_.built;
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

auto light_source_pool::place_(
    vec3i chunk,
    chunk_slot& slot,
    std::span<const vw::content::area_light> lights,
    const light_source_look& look
) -> void {
    forget_(slot);

    const auto count = static_cast<uint32>(lights.size());
    if (count == 0 || light_range_allocator::capacity_for(count) != slot.range.capacity) {
        free_range_(slot);
        slot.range = ranges_.take(count);
        if (ranges_.span() > static_cast<uint32>(mirror_.size())) {
            grow_(ranges_.span());
        }
    }

    for (uint32 index = 0; index < slot.range.capacity; ++index) {
        if (index < count) {
            slot.coarse = slot.coarse || lights[index].coarse;
            write_(
                slot.range.offset + index,
                light_source_of(lights[index], chunk, voxels_->colors, look)
            );
        } else {
            write_(slot.range.offset + index, gpu_light_source{});
        }
    }

    slot.count = count;
    if (count > 0) {
        stats_.boxes += count;
        ++stats_.lit_chunks;
    }
    if (slot.coarse) {
        ++stats_.coarse_chunks;
    }
}

auto light_source_pool::forget_(
    chunk_slot& slot
) -> void {
    if (slot.count > 0) {
        stats_.boxes -= slot.count;
        --stats_.lit_chunks;
    }
    if (slot.coarse) {
        --stats_.coarse_chunks;
    }
    slot.count  = 0;
    slot.coarse = false;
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
                    .low   = at,
                    .shape = pack_light_shape(
                        {1, 1, 1}, spatial::cube::all_faces_mask, light_source_kind::point
                    ),
                    .radiance = light.color * light.intensity,
                    .reach    = light.range * per_unit,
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
