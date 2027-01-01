module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import :vk;

namespace vw::gfx {

namespace {

using layout = gfx::occupancy_clipmap_layout;

constexpr vk::Format brick_format = vk::Format::eR8Uint;

auto memory_type_for(
    vk::PhysicalDevice device, uint32 allowed_types, vk::MemoryPropertyFlags wanted
) -> uint32 {
    const vk::PhysicalDeviceMemoryProperties memory = device.getMemoryProperties();

    for (uint32 type = 0; type < memory.memoryTypeCount; ++type) {
        if ((allowed_types & (1U << type)) != 0 &&
            (memory.memoryTypes[type].propertyFlags & wanted) == wanted) {
            return type;
        }
    }

    throw std::runtime_error("no memory type fits an occupancy image");
}

auto whole_image() -> vk::ImageSubresourceRange {
    vk::ImageSubresourceRange range{};
    range.aspectMask = vk::ImageAspectFlagBits::eColor;
    range.levelCount = 1;
    range.layerCount = 1;
    return range;
}

constexpr vk::PipelineStageFlags reading_stages =
    vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader;

}  // namespace

occupancy_clipmap::occupancy_clipmap(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    const model_occupancy_buffer& model_volumes,
    const material_set& swaying
)
    : context_{&context}
    , descriptor_pool_{descriptor_pool}
    , swaying_{&swaying}
    , scratch_{std::make_unique<::vw::content::voxel_occupancy>()}
    , sway_scratch_{std::make_unique<::vw::content::voxel_occupancy>()} {
    for (int32 level = 0; level < layout::level_count; ++level) {
        levels_[static_cast<std::size_t>(level)].slots.resize(
            static_cast<std::size_t>(layout::slot_count(level))
        );
        stats_.slot_count += static_cast<uint32>(layout::slot_count(level));
    }

    for (auto& frame : frames_) {
        frame.staging = std::make_unique<buffer>(
            context,
            staging_bytes,
            vk::BufferUsageFlagBits::eTransferSrc,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
        frame.mapped = static_cast<uint8*>(frame.staging->map());
        frame.params = std::make_unique<uniform_buffer>(context, sizeof(occupancy_params));
    }

    create_images_();
    create_sets_(model_volumes);
}

occupancy_clipmap::~occupancy_clipmap() {
    const vk::Device device = context_->get_device();

    for (const auto set : sets_) {
        static_cast<void>(device.freeDescriptorSets(descriptor_pool_, set));
    }
    for (auto& level : levels_) {
        destroy_image_(level);
    }
    destroy_image_(sway_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto occupancy_clipmap::create_image_(
    image_state& state, vec3i extent
) -> void {
    const vk::Device device = context_->get_device();

    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e3D;
    image_info.extent    = vk::Extent3D{
        static_cast<uint32>(extent.x), static_cast<uint32>(extent.y), static_cast<uint32>(extent.z)
    };
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = 1;
    image_info.format        = brick_format;
    image_info.tiling        = vk::ImageTiling::eOptimal;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage   = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled;
    image_info.samples = vk::SampleCountFlagBits::e1;
    image_info.sharingMode = vk::SharingMode::eExclusive;

    state.image = vk_must(device.createImage(image_info), "create occupancy image");

    const vk::MemoryRequirements needs = device.getImageMemoryRequirements(state.image);

    vk::MemoryAllocateInfo alloc_info{};
    alloc_info.allocationSize  = needs.size;
    alloc_info.memoryTypeIndex = memory_type_for(
        context_->get_physical_device(),
        needs.memoryTypeBits,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );

    state.memory = vk_must(device.allocateMemory(alloc_info), "allocate occupancy image");
    vk_must(device.bindImageMemory(state.image, state.memory, 0), "bind occupancy image");

    vk::ImageViewCreateInfo view_info{};
    view_info.image            = state.image;
    view_info.viewType         = vk::ImageViewType::e3D;
    view_info.format           = brick_format;
    view_info.subresourceRange = whole_image();

    state.view = vk_must(device.createImageView(view_info), "create occupancy image view");
}

auto occupancy_clipmap::destroy_image_(
    image_state& state
) -> void {
    const vk::Device device = context_->get_device();
    device.destroyImageView(state.view);
    device.destroyImage(state.image);
    device.freeMemory(state.memory);
    state.view     = nullptr;
    state.image    = nullptr;
    state.memory   = nullptr;
    state.readable = false;
}

auto occupancy_clipmap::slot_index_(
    vec3i chunk, int32 level
) const -> int32 {
    return gfx::occupancy_slot_index(gfx::occupancy_slot_of(chunk, level, span_), level, span_);
}

auto occupancy_clipmap::holds_(
    vec3i chunk, int32 level
) const -> bool {
    return gfx::occupancy_window_holds(
        chunk, levels_[static_cast<std::size_t>(level)].origin, level, span_
    );
}

auto occupancy_clipmap::resize_level_(
    int32 level, occupancy_span span
) -> void {
    auto& state = levels_[static_cast<std::size_t>(level)];
    for (std::size_t index = 0; index < state.slots.size(); ++index) {
        mark_(state, level, index, false, false);
    }
    stats_.slot_count -= static_cast<uint32>(state.slots.size());
    state.slots.assign(static_cast<std::size_t>(layout::slot_count(level, span)), slot{});
    stats_.slot_count += static_cast<uint32>(state.slots.size());
    state.queue.clear();
    state.queue_head = 0;
    state.waiting    = 0;
    state.stale      = true;

    destroy_image_(state);
    create_image_(state, layout::texture_extent(level, span));
}

// см. docs/architecture/rendering.md#ключевой-свет-и-лучи-по-занятости
auto occupancy_clipmap::set_span(
    occupancy_span span
) -> void {
    if (span == span_) {
        return;
    }
    vk_must(context_->get_device().waitIdle(), "wait to resize the occupancy window");

    for (int32 level = 0; level < layout::level_count; ++level) {
        if (layout::window_chunks(level, span) != layout::window_chunks(level, span_)) {
            resize_level_(level, span);
        }
    }
    span_ = span;
    write_level_images_();
}

auto occupancy_clipmap::create_images_() -> void {
    const vk::Device device = context_->get_device();

    for (std::size_t index = 0; index < levels_.size(); ++index) {
        create_image_(levels_[index], layout::texture_extent(static_cast<int32>(index)));
    }
    create_image_(sway_, layout::texture_extent(sway_level));

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter     = vk::Filter::eNearest;
    sampler_info.minFilter     = vk::Filter::eNearest;
    sampler_info.mipmapMode    = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU  = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeV  = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeW  = vk::SamplerAddressMode::eRepeat;
    sampler_info.maxAnisotropy = 1.0f;

    sampler_ = vk_must(device.createSampler(sampler_info), "create occupancy sampler");
}

auto occupancy_clipmap::create_sets_(
    const model_occupancy_buffer& model_volumes
) -> void {
    const vk::Device device = context_->get_device();

    constexpr vk::ShaderStageFlags readers =
        vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;

    std::array<vk::DescriptorSetLayoutBinding, 4> bindings{};
    bindings[3].binding         = 3;
    bindings[3].descriptorType  = vk::DescriptorType::eCombinedImageSampler;
    bindings[3].descriptorCount = 1;
    bindings[3].stageFlags      = readers;
    bindings[2].binding         = 2;
    bindings[2].descriptorType  = vk::DescriptorType::eStorageBuffer;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags      = readers;
    bindings[0].binding         = 0;
    bindings[0].descriptorType  = vk::DescriptorType::eUniformBuffer;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags      = readers;
    bindings[1].binding         = 1;
    bindings[1].descriptorType  = vk::DescriptorType::eCombinedImageSampler;
    bindings[1].descriptorCount = static_cast<uint32>(layout::level_count);
    bindings[1].stageFlags      = readers;

    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create occupancy set layout"
    );

    std::array<vk::DescriptorSetLayout, frames_in_flight> layouts{};
    layouts.fill(set_layout_);

    const auto sets = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate occupancy descriptor sets"
    );

    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        sets_[frame] = sets[frame];

        vk::DescriptorBufferInfo params_info{};
        params_info.buffer = frames_[frame].params->get_buffer();
        params_info.offset = 0;
        params_info.range  = sizeof(occupancy_params);

        vk::DescriptorBufferInfo volumes_info{};
        volumes_info.buffer = model_volumes.get_buffer();
        volumes_info.offset = 0;
        volumes_info.range  = model_occupancy_buffer::byte_size();

        vk::DescriptorImageInfo sway_info{};
        sway_info.sampler     = sampler_;
        sway_info.imageView   = sway_.view;
        sway_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        std::array<vk::WriteDescriptorSet, 3> writes{};
        writes[1].dstSet          = sets_[frame];
        writes[1].dstBinding      = 3;
        writes[1].descriptorType  = vk::DescriptorType::eCombinedImageSampler;
        writes[1].descriptorCount = 1;
        writes[1].pImageInfo      = &sway_info;
        writes[2].dstSet          = sets_[frame];
        writes[2].dstBinding      = 2;
        writes[2].descriptorType  = vk::DescriptorType::eStorageBuffer;
        writes[2].descriptorCount = 1;
        writes[2].pBufferInfo     = &volumes_info;
        writes[0].dstSet          = sets_[frame];
        writes[0].dstBinding      = 0;
        writes[0].descriptorType  = vk::DescriptorType::eUniformBuffer;
        writes[0].descriptorCount = 1;
        writes[0].pBufferInfo     = &params_info;

        device.updateDescriptorSets(writes, nullptr);
    }
    write_level_images_();
}

auto occupancy_clipmap::write_level_images_() -> void {
    std::array<vk::DescriptorImageInfo, layout::level_count> images{};
    for (std::size_t level = 0; level < images.size(); ++level) {
        images[level].sampler     = sampler_;
        images[level].imageView   = levels_[level].view;
        images[level].imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }

    std::array<vk::WriteDescriptorSet, frames_in_flight> writes{};
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        writes[frame].dstSet          = sets_[frame];
        writes[frame].dstBinding      = 1;
        writes[frame].descriptorType  = vk::DescriptorType::eCombinedImageSampler;
        writes[frame].descriptorCount = static_cast<uint32>(images.size());
        writes[frame].pImageInfo      = images.data();
    }
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto occupancy_clipmap::mark_(
    level_state& state, int32 level, std::size_t index, bool known, bool hollow
) -> void {
    slot& held = state.slots[index];

    const bool was_told = held.valid && !held.hollow;
    const bool told     = known && !hollow;

    if (held.valid != known) {
        stats_.valid_slots += known ? 1U : ~0U;
    }
    held.valid  = known;
    held.hollow = hollow;

    if (was_told == told) {
        return;
    }

    const auto bit  = static_cast<std::size_t>(layout::first_valid_bit(level)) + index;
    const uint32 at = 1U << (bit & 31);
    if (told) {
        params_.valid[bit >> 7][(bit >> 5) & 3] |= at;
    } else {
        params_.valid[bit >> 7][(bit >> 5) & 3] &= ~at;
    }
    frames_behind_ = frames_in_flight;
}

auto occupancy_clipmap::forget_everything_() -> void {
    params_            = occupancy_params{};
    stats_.valid_slots = 0;
    frames_behind_     = frames_in_flight;

    for (auto& level : levels_) {
        for (auto& held : level.slots) {
            held = slot{};
        }
        level.queue.clear();
        level.queue_head = 0;
        level.waiting    = 0;
    }
    touched_.clear();
    touched_head_ = 0;
}

auto occupancy_clipmap::enqueue_(
    level_state& state, int32 index
) -> void {
    auto& held = state.slots[static_cast<std::size_t>(index)];
    if (held.queued) {
        return;
    }
    held.queued = true;
    ++state.waiting;
    state.queue.push_back(index);
}

auto occupancy_clipmap::move_window_(
    int32 level, vec3i origin
) -> void {
    auto& state  = levels_[static_cast<std::size_t>(level)];
    state.origin = origin;
    state.stale  = false;

    const vec3i side = layout::window_chunks(level, span_);
    params_.origin[static_cast<std::size_t>(level)] =
        vec4<int32>{origin.x, origin.y, origin.z, side.x};
    frames_behind_ = frames_in_flight;

    for (int32 z = 0; z < side.z; ++z) {
        for (int32 y = 0; y < side.y; ++y) {
            for (int32 x = 0; x < side.x; ++x) {
                const vec3i chunk{origin.x + x, origin.y + y, origin.z + z};
                const int32 index = slot_index_(chunk, level);

                auto& held = state.slots[static_cast<std::size_t>(index)];
                if (held.assigned && held.chunk == chunk) {
                    continue;
                }

                mark_(state, level, static_cast<std::size_t>(index), false, false);

                held.chunk    = chunk;
                held.assigned = true;
                held.valid    = false;
                held.touched  = false;
                enqueue_(state, index);
            }
        }
    }
}

auto occupancy_clipmap::awaiting_edit(
    vec3i at
) const -> bool {
    constexpr int32 coarsest = layout::level_count - 1;
    const auto coord         = occupancy_chunk_of(at);
    const auto& held =
        levels_[static_cast<std::size_t>(coarsest)]
            .slots[static_cast<std::size_t>(slot_index_(coord, coarsest))];
    return held.chunk == coord && held.touched;
}

auto occupancy_clipmap::coarsest_slot_(
    vec3i chunk
) -> slot& {
    constexpr int32 coarsest = layout::level_count - 1;
    return levels_[static_cast<std::size_t>(coarsest)]
        .slots[static_cast<std::size_t>(slot_index_(chunk, coarsest))];
}

auto occupancy_clipmap::touch_(
    const ecs::occupancy_change& change
) -> void {
    constexpr int32 coarsest = layout::level_count - 1;

    const auto& widest = levels_[static_cast<std::size_t>(coarsest)];
    if (change.whole_column) {
        const vec3i window = layout::window_chunks(coarsest, span_);
        if (change.chunk.x < widest.origin.x || change.chunk.x >= widest.origin.x + window.x ||
            change.chunk.z < widest.origin.z || change.chunk.z >= widest.origin.z + window.z) {
            return;
        }
        for (int32 y = widest.origin.y; y < widest.origin.y + window.y; ++y) {
            touch_({.chunk = {change.chunk.x, y, change.chunk.z}});
        }
        return;
    }
    if (!holds_(change.chunk, coarsest)) {
        return;
    }

    auto& held = coarsest_slot_(change.chunk);
    if (held.touched) {
        for (std::size_t at = touched_head_; at < touched_.size(); ++at) {
            if (touched_[at].chunk == change.chunk && touched_[at] != change) {
                touched_[at].whole_chunk = true;
            }
        }
        return;
    }
    held.touched = true;
    touched_.push_back(change);
}

auto occupancy_clipmap::update(
    ecs::world& world, const vec3f& eye, uint32 frame
) -> void {
    auto& current = frames_[frame];
    for (auto& copies : current.copies) {
        copies.clear();
    }
    current.sway_copies.clear();
    stats_.packed_frame = 0;
    stats_.pack_ms      = 0.0F;

    const auto* grid = world.system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        write_params_(current);
        return;
    }

    units_per_voxel_ = static_cast<float32>(grid->world_units_per_voxel());

    const vec3i centre_voxel = math::floor_to_int(eye / units_per_voxel_);
    centre_chunk_            = gfx::occupancy_chunk_of(centre_voxel);
    centre_voxel_            = centre_voxel;

    std::optional<std::span<const ecs::occupancy_change>> changes;
    if (grid == grid_) {
        changes = grid->occupancy_changes_since(seen_serial_);
    }
    const auto edits       = grid->edits_since(seen_edit_);
    const bool starts_over = !changes || !edits;
    if (starts_over) {
        forget_everything_();
        grid_ = grid;
    }

    for (int32 level = 0; level < layout::level_count; ++level) {
        const vec3i origin = gfx::occupancy_window_origin(centre_voxel, level, span_);
        const auto& state  = levels_[static_cast<std::size_t>(level)];
        if (starts_over || state.stale || origin != state.origin) {
            move_window_(level, origin);
        }
    }

    if (!starts_over) {
        motion_only_.assign(changes->size(), 0);
        for (const auto& batch : *edits) {
            for (const auto& delta : batch.chunks) {
                if (delta.settled && !delta.occupancy_serial) {
                    touch_({.chunk = delta.coord});
                }
                if (delta.motion_only && delta.occupancy_serial > seen_serial_) {
                    motion_only_[static_cast<std::size_t>(
                        delta.occupancy_serial - seen_serial_ - 1
                    )] = 1;
                }
            }
        }
        for (std::size_t i = 0; i < changes->size(); ++i) {
            if (!motion_only_[i]) {
                touch_((*changes)[i]);
            }
        }
    }
    seen_edit_   = grid->edit_serial();
    seen_serial_ = grid->occupancy_serial();

    pack_queued_(*grid, world.resource<frame_budget>(), current);
    write_params_(current);
}

auto occupancy_clipmap::read_chunk_(
    const ecs::world_grid& grid, vec3i chunk
) -> ::vw::content::model_fill {
    sways_ = false;

    const ecs::chunk* placed = grid.find_chunk(chunk);
    if (placed == nullptr) {
        return grid.chunk_kind(chunk) == ecs::world_chunk_kind::stone ?
            ::vw::content::model_fill::solid :
            ::vw::content::model_fill::air;
    }

    const auto& volume = *placed->get_volume();
    const auto view    = volume.stationary_voxels();
    const auto fill =
        volume.stationary_snapshot() ? ::vw::content::scan_fill(view) : placed->get_fill();
    if (fill != ::vw::content::model_fill::mixed) {
        return fill;
    }
    if (!view.valid() || !::vw::content::build_rows_page_by_page(view, *scratch_)) {
        return ::vw::content::model_fill::air;
    }
    sways_ = swaying_->any() && ::vw::content::build_rows_of(view, *sway_scratch_, *swaying_);
    return ::vw::content::model_fill::mixed;
}

auto occupancy_clipmap::has_room_for_(
    int32 level
) const -> bool {
    const std::size_t sway = level == 0 ? ::vw::content::occupancy_brick_count(sway_level) : 0;
    return staged_ + ::vw::content::occupancy_brick_count(level) + sway <= staging_bytes;
}

auto occupancy_clipmap::stage_(
    frame_state& frame, int32 level, slot& held, ::vw::content::model_fill fill
) -> void {
    const int32 across = layout::bricks_per_chunk(level);
    const auto bytes   = ::vw::content::occupancy_brick_count(level);

    const std::span<uint8> bricks{frame.mapped + staged_, bytes};
    if (fill == ::vw::content::model_fill::mixed) {
        ::vw::content::pack_occupancy_bricks(*scratch_, level, bricks);
    } else {
        std::ranges::fill(
            bricks, fill == ::vw::content::model_fill::solid ? uint8{0xFF} : uint8{0}
        );
    }

    const vec3i slot_at = gfx::occupancy_slot_of(held.chunk, level, span_);

    vk::BufferImageCopy region{};
    region.bufferOffset                = staged_;
    region.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = vk::Offset3D{slot_at.x * across, slot_at.y * across, slot_at.z * across};
    region.imageExtent = vk::Extent3D{
        static_cast<uint32>(across), static_cast<uint32>(across), static_cast<uint32>(across)
    };
    frame.copies[static_cast<std::size_t>(level)].push_back(region);

    staged_ += bytes;
    if (level == 0) {
        stage_sway_(frame, held, fill);
    }
    mark_(
        levels_[static_cast<std::size_t>(level)],
        level,
        static_cast<std::size_t>(slot_index_(held.chunk, level)),
        true,
        fill == ::vw::content::model_fill::air
    );
    ++stats_.packed_frame;
}

auto occupancy_clipmap::stage_coarser_(
    frame_state& frame, int32 level, vec3i chunk, ::vw::content::model_fill fill
) -> void {
    for (int32 coarser = level + 1; coarser < layout::level_count; ++coarser) {
        if (!holds_(chunk, coarser) || !has_room_for_(coarser)) {
            continue;
        }
        auto& held =
            levels_[static_cast<std::size_t>(coarser)]
                .slots[static_cast<std::size_t>(slot_index_(chunk, coarser))];
        if (held.queued && held.chunk == chunk) {
            held.queued = false;
            --levels_[static_cast<std::size_t>(coarser)].waiting;
            stage_(frame, coarser, held, fill);
        }
    }
}

auto occupancy_clipmap::stage_sway_(
    frame_state& frame, const slot& held, ::vw::content::model_fill fill
) -> void {
    const int32 across = layout::bricks_per_chunk(sway_level);
    const auto bytes   = ::vw::content::occupancy_brick_count(sway_level);

    const std::span<uint8> bricks{frame.mapped + staged_, bytes};
    if (fill == ::vw::content::model_fill::mixed && sways_) {
        ::vw::content::pack_grown_occupancy_bricks(*sway_scratch_, sway_level, bricks);
    } else {
        std::ranges::fill(bricks, uint8{0});
    }

    const vec3i slot_at = gfx::occupancy_slot_of(held.chunk, sway_level);

    vk::BufferImageCopy region{};
    region.bufferOffset                = staged_;
    region.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = vk::Offset3D{slot_at.x * across, slot_at.y * across, slot_at.z * across};
    region.imageExtent = vk::Extent3D{
        static_cast<uint32>(across), static_cast<uint32>(across), static_cast<uint32>(across)
    };
    frame.sway_copies.push_back(region);
    staged_ += bytes;
}

auto occupancy_clipmap::pack_queued_(
    const ecs::world_grid& grid, frame_budget& budget, frame_state& frame
) -> void {
    const auto started = std::chrono::steady_clock::now();

    budget_slice slice{budget, pack_budget_ms};

    staged_            = 0;
    bool out_of_budget = false;

    while (!out_of_budget && touched_head_ < touched_.size()) {
        if (staged_ + (::vw::content::occupancy_brick_count(0) * 2) > staging_bytes) {
            out_of_budget = true;
            break;
        }

        const ecs::occupancy_change change = touched_[touched_head_++];
        const vec3i chunk                  = change.chunk;
        coarsest_slot_(chunk).touched      = false;

        const auto fill = read_chunk_(grid, chunk);
        for (int32 level = 0; level < layout::level_count; ++level) {
            auto& state = levels_[static_cast<std::size_t>(level)];
            if (!holds_(chunk, level)) {
                continue;
            }
            stage_(
                frame, level, state.slots[static_cast<std::size_t>(slot_index_(chunk, level))], fill
            );
        }

        slice.done_one();
        out_of_budget = fill == ::vw::content::model_fill::mixed && slice.exhausted();
    }

    if (touched_head_ == touched_.size()) {
        touched_.clear();
        touched_head_ = 0;
    }

    uint32 queued = static_cast<uint32>(touched_.size() - touched_head_);

    for (int32 level = 0; level < layout::level_count; ++level) {
        auto& state = levels_[static_cast<std::size_t>(level)];

        while (!out_of_budget && state.queue_head < state.queue.size()) {
            if (!has_room_for_(level)) {
                out_of_budget = true;
                break;
            }

            const int32 index = state.queue[state.queue_head++];
            auto& held        = state.slots[static_cast<std::size_t>(index)];
            if (!held.queued) {
                continue;
            }
            held.queued = false;
            --state.waiting;

            const auto fill = read_chunk_(grid, held.chunk);
            stage_(frame, level, held, fill);
            stage_coarser_(frame, level, held.chunk, fill);

            slice.done_one();
            out_of_budget = fill == ::vw::content::model_fill::mixed && slice.exhausted();
        }

        if (state.queue_head == state.queue.size()) {
            state.queue.clear();
            state.queue_head = 0;
        }
        queued += state.waiting;
    }

    const std::chrono::duration<float32, std::milli> spent =
        std::chrono::steady_clock::now() - started;

    stats_.pack_ms      = spent.count();
    stats_.pack_peak_ms = std::max(stats_.pack_peak_ms, stats_.pack_ms);
    stats_.queued       = queued;
    stats_.packed_total += stats_.packed_frame;
    stats_.uploaded_bytes += staged_;
}

auto occupancy_clipmap::write_params_(
    frame_state& frame
) -> void {
    if (frames_behind_ == 0 && frame.params_written) {
        return;
    }
    if (frames_behind_ > 0) {
        --frames_behind_;
    }

    frame.params->copy_from_struct(params_);
    frame.params_written = true;
}

auto occupancy_clipmap::record_upload_(
    vk::CommandBuffer cmd,
    image_state& state,
    std::span<const vk::BufferImageCopy> copies,
    vk::Buffer staging
) -> void {
    if (copies.empty() && state.readable) {
        return;
    }

    vk::ImageMemoryBarrier to_write{};
    to_write.srcAccessMask = state.readable ? vk::AccessFlagBits::eShaderRead : vk::AccessFlags{};
    to_write.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
    to_write.oldLayout =
        state.readable ? vk::ImageLayout::eShaderReadOnlyOptimal : vk::ImageLayout::eUndefined;
    to_write.newLayout           = vk::ImageLayout::eTransferDstOptimal;
    to_write.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
    to_write.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
    to_write.image               = state.image;
    to_write.subresourceRange    = whole_image();

    cmd.pipelineBarrier(
        state.readable ?
            reading_stages :
            vk::PipelineStageFlags{vk::PipelineStageFlagBits::eTopOfPipe},
        vk::PipelineStageFlagBits::eTransfer,
        {},
        nullptr,
        nullptr,
        to_write
    );

    if (!copies.empty()) {
        cmd.copyBufferToImage(staging, state.image, vk::ImageLayout::eTransferDstOptimal, copies);
    }

    vk::ImageMemoryBarrier to_read{};
    to_read.srcAccessMask       = vk::AccessFlagBits::eTransferWrite;
    to_read.dstAccessMask       = vk::AccessFlagBits::eShaderRead;
    to_read.oldLayout           = vk::ImageLayout::eTransferDstOptimal;
    to_read.newLayout           = vk::ImageLayout::eShaderReadOnlyOptimal;
    to_read.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
    to_read.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
    to_read.image               = state.image;
    to_read.subresourceRange    = whole_image();

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, reading_stages, {}, nullptr, nullptr, to_read
    );

    state.readable = true;
}

auto occupancy_clipmap::record_uploads(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    auto& current            = frames_[frame];
    const vk::Buffer staging = current.staging->get_buffer();

    for (std::size_t level = 0; level < levels_.size(); ++level) {
        record_upload_(cmd, levels_[level], current.copies[level], staging);
    }
    record_upload_(cmd, sway_, current.sway_copies, staging);
}

}  // namespace vw::gfx
