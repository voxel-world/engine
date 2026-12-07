module vw.gfx;

import std;
import vulkan;
import vw.core;
import :vk;

namespace vw::gfx {
namespace {

constexpr vk::Format atlas_format = vk::Format::eR16Unorm;
constexpr float32 chunk_side      = static_cast<float32>(occupancy_clipmap_layout::chunk_voxels);
constexpr float32 open_column     = 1.0e9F;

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

    throw std::runtime_error("no memory type fits the shadow atlas");
}

auto atlas_range() -> vk::ImageSubresourceRange {
    return {
        .aspectMask     = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = shadow_atlas_layers,
    };
}

auto to_float(
    vec3i value
) -> vec3f {
    return {
        static_cast<float32>(value.x), static_cast<float32>(value.y), static_cast<float32>(value.z)
    };
}

}  // namespace

shadow_atlas::shadow_atlas(
    vulkan_context& context,
    deletion_queue& deletion,
    vk::DescriptorPool descriptor_pool,
    const shadow_trace_layouts& layouts
)
    : context_{&context}, deletion_{&deletion}, descriptor_pool_{descriptor_pool} {
    create_image_();
    create_layouts_();
    create_pipeline_(layouts);
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        reserve_(frame, first_records, first_jobs, first_blocks);
    }
}

shadow_atlas::~shadow_atlas() {
    const vk::Device device = context_->get_device();
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(pipeline_layout_);
    if (descriptor_pool_) {
        static_cast<void>(device.freeDescriptorSets(descriptor_pool_, trace_sets_));
        static_cast<void>(device.freeDescriptorSets(descriptor_pool_, sampled_sets_));
    }
    device.destroyDescriptorSetLayout(trace_layout_);
    device.destroyDescriptorSetLayout(sampled_layout_);
    device.destroySampler(sampler_);
    device.destroyImageView(view_);
    device.destroyImage(image_);
    device.freeMemory(image_memory_);
}

auto shadow_atlas::create_image_() -> void {
    const vk::Device device = context_->get_device();

    const vk::FormatProperties support =
        context_->get_physical_device().getFormatProperties(atlas_format);
    if (!(support.optimalTilingFeatures & vk::FormatFeatureFlagBits::eStorageImage)) {
        throw std::runtime_error("shadow atlas: R16 unorm storage images are not supported");
    }

    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e2D;
    image_info.extent    = vk::Extent3D{
        static_cast<uint32>(shadow_atlas_width), static_cast<uint32>(shadow_atlas_height), 1
    };
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = shadow_atlas_layers;
    image_info.format        = atlas_format;
    image_info.tiling        = vk::ImageTiling::eOptimal;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage         = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
    image_info.samples       = vk::SampleCountFlagBits::e1;
    image_info.sharingMode   = vk::SharingMode::eExclusive;
    image_                   = vk_must(device.createImage(image_info), "create shadow atlas image");

    const vk::MemoryRequirements needs = device.getImageMemoryRequirements(image_);
    vk::MemoryAllocateInfo alloc_info{};
    alloc_info.allocationSize  = needs.size;
    alloc_info.memoryTypeIndex = memory_type_for(
        context_->get_physical_device(),
        needs.memoryTypeBits,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );
    image_memory_ = vk_must(device.allocateMemory(alloc_info), "allocate shadow atlas image");
    vk_must(device.bindImageMemory(image_, image_memory_, 0), "bind shadow atlas image");

    vk::ImageViewCreateInfo view_info{};
    view_info.image            = image_;
    view_info.viewType         = vk::ImageViewType::e2DArray;
    view_info.format           = atlas_format;
    view_info.subresourceRange = atlas_range();
    view_ = vk_must(device.createImageView(view_info), "create shadow atlas view");

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter     = vk::Filter::eNearest;
    sampler_info.minFilter     = vk::Filter::eNearest;
    sampler_info.mipmapMode    = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.maxAnisotropy = 1.0F;
    sampler_ = vk_must(device.createSampler(sampler_info), "create shadow atlas sampler");
}

auto shadow_atlas::create_layouts_() -> void {
    const vk::Device device = context_->get_device();

    const std::array trace_bindings{
        vk::DescriptorSetLayoutBinding{
            .binding         = 0,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 2,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
    };
    trace_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(trace_bindings.size()),
            .pBindings    = trace_bindings.data(),
        }),
        "create shadow trace set layout"
    );

    constexpr vk::ShaderStageFlags readers =
        vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eFragment;
    const std::array sampled_bindings{
        vk::DescriptorSetLayoutBinding{
            .binding         = 0,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags      = readers,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = readers,
        },
    };
    sampled_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(sampled_bindings.size()),
            .pBindings    = sampled_bindings.data(),
        }),
        "create shadow atlas set layout"
    );

    const auto allocate =
        [&](vk::DescriptorSetLayout layout,
            std::array<vk::DescriptorSet, frames_in_flight>& out,
            const char* what) {
            const std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, layout);
            const auto sets = vk_must(
                device.allocateDescriptorSets({
                    .descriptorPool     = descriptor_pool_,
                    .descriptorSetCount = frames_in_flight,
                    .pSetLayouts        = layouts.data(),
                }),
                what
            );
            std::ranges::copy(sets, out.begin());
        };
    allocate(trace_layout_, trace_sets_, "allocate shadow trace sets");
    allocate(sampled_layout_, sampled_sets_, "allocate shadow atlas sets");
}

auto shadow_atlas::create_pipeline_(
    const shadow_trace_layouts& layouts
) -> void {
    shader_ =
        std::make_unique<shader>(*context_, "shaders/shadow_trace.comp.spv", shader_type::COMPUTE);

    const std::array set_layouts{
        layouts.uniform,
        trace_layout_,
        layouts.occupancy,
        layouts.models,
    };
    pipeline_layout_ = vk_must(
        context_->get_device().createPipelineLayout({
            .setLayoutCount = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts    = set_layouts.data(),
        }),
        "create shadow trace pipeline layout"
    );
    pipeline_ = vk_must(
        context_->get_device().createComputePipeline(
            nullptr, {.stage = shader_->get_stage_info(), .layout = pipeline_layout_}
        ),
        "create shadow trace pipeline"
    );
}

auto shadow_atlas::reserve_(
    uint32 frame, uint32 tiles, uint32 jobs, uint32 blocks
) -> void {
    frame_buffers& held = buffers_[frame];
    const bool fits     = held.tiles != nullptr && tiles <= held.tile_capacity &&
        jobs <= held.job_capacity && blocks <= held.block_capacity;
    if (fits) {
        return;
    }

    const auto grow = [](uint32 capacity, uint32 needed, uint32 first) -> uint32 {
        capacity = std::max(capacity, first);
        while (capacity < needed) {
            capacity *= 2;
        }
        return capacity;
    };
    held.tile_capacity  = grow(held.tile_capacity, tiles, first_records);
    held.job_capacity   = grow(held.job_capacity, jobs, first_jobs);
    held.block_capacity = grow(held.block_capacity, blocks, first_blocks);

    const auto replace = [&](std::unique_ptr<storage_buffer>& slot, vk::DeviceSize bytes) {
        auto fresh = std::make_unique<storage_buffer>(*context_, bytes);
        if (slot != nullptr) {
            deletion_->retire(std::exchange(slot, std::move(fresh)));
        } else {
            slot = std::move(fresh);
        }
    };
    replace(held.tiles, vk::DeviceSize{held.tile_capacity} * sizeof(gpu_shadow_tile));
    replace(held.jobs, vk::DeviceSize{held.job_capacity} * sizeof(gpu_shadow_job));
    replace(held.blocks, vk::DeviceSize{held.block_capacity} * sizeof(gpu_shadow_block));
    write_sets_(frame);
}

auto shadow_atlas::write_sets_(
    uint32 frame
) -> void {
    const frame_buffers& held = buffers_[frame];

    const vk::DescriptorImageInfo storage{
        .sampler = nullptr, .imageView = view_, .imageLayout = vk::ImageLayout::eGeneral
    };
    const vk::DescriptorImageInfo sampled{
        .sampler = sampler_, .imageView = view_, .imageLayout = vk::ImageLayout::eGeneral
    };
    const auto whole = [](const storage_buffer& source) {
        return vk::DescriptorBufferInfo{
            .buffer = source.get_buffer(), .offset = 0, .range = vk::WholeSize
        };
    };
    const vk::DescriptorBufferInfo jobs   = whole(*held.jobs);
    const vk::DescriptorBufferInfo blocks = whole(*held.blocks);
    const vk::DescriptorBufferInfo tiles  = whole(*held.tiles);

    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet          = trace_sets_[frame],
            .dstBinding      = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .pImageInfo      = &storage,
        },
        vk::WriteDescriptorSet{
            .dstSet          = trace_sets_[frame],
            .dstBinding      = 1,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &jobs,
        },
        vk::WriteDescriptorSet{
            .dstSet          = trace_sets_[frame],
            .dstBinding      = 2,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &blocks,
        },
        vk::WriteDescriptorSet{
            .dstSet          = sampled_sets_[frame],
            .dstBinding      = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo      = &sampled,
        },
        vk::WriteDescriptorSet{
            .dstSet          = sampled_sets_[frame],
            .dstBinding      = 1,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &tiles,
        },
    };
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto shadow_atlas::gather_changes_(
    std::span<const packed_change> changes
) -> void {
    changed_.clear();
    for (const packed_change& packed : changes) {
        if (packed.level != 0 && packed.level != packed_change::every_level) {
            continue;
        }

        const ecs::occupancy_change& change = packed.change;
        const vec3f corner                  = to_float(change.chunk) * chunk_side;
        if (change.whole_column) {
            changed_.push_back({
                .low  = {corner.x, -open_column, corner.z},
                .high = {corner.x + chunk_side, open_column, corner.z + chunk_side},
            });
        } else if (change.whole_chunk) {
            changed_.push_back(
                {.low = corner, .high = corner + vec3f{chunk_side, chunk_side, chunk_side}}
            );
        } else {
            const vec3f cell = to_float(change.position);
            changed_.push_back({.low = cell, .high = cell + vec3f{1.0F, 1.0F, 1.0F}});
        }
    }
}

auto shadow_atlas::update(
    std::span<const gpu_light_source> records,
    vec3f eye,
    std::span<const packed_change> changes,
    std::span<const shadow_object> objects,
    uint32 frame
) -> void {
    gather_changes_(changes);
    planner_.plan(records, eye, changed_, objects, settings_);

    const std::span<const gpu_shadow_tile> tiles = planner_.tiles();
    jobs_.clear();
    blocks_.clear();
    for (const shadow_job_order& order : planner_.jobs()) {
        const gpu_shadow_tile& tile    = tiles[order.record];
        const gpu_light_source& source = records[order.record];
        const auto job                 = static_cast<uint32>(jobs_.size());
        const shadow_place place       = unpack_shadow_place(tile.place);
        const int32 per_side           = shadow_tile_side(place.size_class) / shadow_trace_block;

        jobs_.push_back({
            .origin    = tile.origin,
            .range     = tile.range,
            .skip_low  = source.low,
            .place     = tile.place,
            .skip_high = source.high,
            .layer     = order.layer,
        });
        for (int32 y = 0; y < per_side; ++y) {
            for (int32 x = 0; x < per_side; ++x) {
                blocks_.push_back({
                    .job   = job,
                    .block = static_cast<uint32>(x) | (static_cast<uint32>(y) << 16U),
                });
            }
        }
    }

    reserve_(
        frame,
        std::max(static_cast<uint32>(tiles.size()), 1U),
        static_cast<uint32>(jobs_.size()),
        static_cast<uint32>(blocks_.size())
    );
    frame_buffers& held = buffers_[frame];
    if (!tiles.empty()) {
        held.tiles->copy_from(tiles.data(), tiles.size_bytes());
    } else {
        held.tiles->copy_from_struct(gpu_shadow_tile{});
    }
    if (!jobs_.empty()) {
        held.jobs->copy_from(jobs_.data(), jobs_.size() * sizeof(gpu_shadow_job));
        held.blocks->copy_from(blocks_.data(), blocks_.size() * sizeof(gpu_shadow_block));
    }
    held.block_count = static_cast<uint32>(blocks_.size());
}

auto shadow_atlas::record_trace(
    vk::CommandBuffer cmd, const shadow_trace_sets& sets, uint32 frame
) -> void {
    constexpr vk::PipelineStageFlags readers =
        vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eFragmentShader;

    if (!laid_out_) {
        cmd.pipelineBarrier(
            vk::PipelineStageFlagBits::eTopOfPipe,
            vk::PipelineStageFlagBits::eComputeShader,
            {},
            nullptr,
            nullptr,
            vk::ImageMemoryBarrier{
                .srcAccessMask       = {},
                .dstAccessMask       = vk::AccessFlagBits::eShaderWrite,
                .oldLayout           = vk::ImageLayout::eUndefined,
                .newLayout           = vk::ImageLayout::eGeneral,
                .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
                .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
                .image               = image_,
                .subresourceRange    = atlas_range(),
            }
        );
        laid_out_ = true;
    }

    const uint32 blocks = buffers_[frame].block_count;
    if (blocks == 0) {
        return;
    }

    cmd.pipelineBarrier(
        readers,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderRead,
            .dstAccessMask = vk::AccessFlagBits::eShaderWrite,
        },
        nullptr,
        nullptr
    );

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline_);
    const std::array bound{sets.uniform, trace_sets_[frame], sets.occupancy, sets.models};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, pipeline_layout_, 0, bound, nullptr);
    cmd.dispatch(blocks, 1, 1);

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        readers,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );
}

}  // namespace vw::gfx
