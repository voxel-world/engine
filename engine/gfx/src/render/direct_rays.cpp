module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr uint32 image_first   = direct_rays::sampled_bindings;
constexpr uint32 buffer_first  = image_first + direct_rays::image_bindings;
constexpr uint32 binding_count = buffer_first + direct_rays::buffer_bindings;

auto groups_of(
    uint32 size
) -> uint32 {
    return (size + direct_rays::group_size - 1) / direct_rays::group_size;
}

}  // namespace

auto direct_cells_of(
    vec2<uint32> extent
) -> vec2<uint32> {
    return vec2<uint32>{(extent.x + 1) / 2, (extent.y + 1) / 2};
}

auto direct_probes_of(
    vec2<uint32> extent
) -> vec2<uint32> {
    return {
        (extent.x + direct_probe_stride - 1) / direct_probe_stride,
        (extent.y + direct_probe_stride - 1) / direct_probe_stride,
    };
}

auto direct_rays_push_of(
    vec2<uint32> extent, uint32 frame, uint32 flags
) -> direct_rays_push {
    return direct_rays_push{
        .extent = vec4<uint32>{extent.x, extent.y, frame, flags},
        .tune   = vec4f{
            static_cast<float32>(direct_history_frames),
            direct_spatial_cells,
            static_cast<float32>(direct_spatial_taps),
            static_cast<float32>(direct_initial_draws),
        },
    };
}

direct_rays::direct_rays(
    vulkan_context& context,
    deletion_queue& deletion,
    vk::DescriptorPool descriptor_pool,
    const direct_rays_layouts& layouts,
    vk::Extent2D extent
)
    : context_(&context)
    , deletion_(&deletion)
    , descriptor_pool_(descriptor_pool)
    , extent_(extent)
    , sample_shader_(context, "shaders/direct_sample.comp.spv", shader_type::COMPUTE)
    , shade_shader_(context, "shaders/direct_shade.comp.spv", shader_type::COMPUTE)
    , denoise_shader_(context, "shaders/direct_denoise.comp.spv", shader_type::COMPUTE)
    , reference_shader_(context, "shaders/direct_reference.comp.spv", shader_type::COMPUTE) {
    const vk::Device device = context_->get_device();

    sampler_ = vk_must(
        device.createSampler({
            .magFilter    = vk::Filter::eNearest,
            .minFilter    = vk::Filter::eNearest,
            .mipmapMode   = vk::SamplerMipmapMode::eNearest,
            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        }),
        "create direct rays sampler"
    );

    std::array<vk::DescriptorSetLayoutBinding, binding_count> bindings{};
    for (uint32 binding = 0; binding < binding_count; ++binding) {
        const vk::DescriptorType type = binding < image_first ?
            vk::DescriptorType::eCombinedImageSampler :
            binding < buffer_first ?
            vk::DescriptorType::eStorageImage :
            vk::DescriptorType::eStorageBuffer;
        bindings[binding]             = {
                        .binding         = binding,
                        .descriptorType  = type,
                        .descriptorCount = 1,
                        .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create direct rays descriptor set layout"
    );

    const std::array set_layouts{
        layouts.uniform,
        set_layout_,
        layouts.occupancy,
        layouts.lights,
        layouts.emitters,
        layouts.candidates,
        layouts.models,
    };
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(direct_rays_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create direct rays pipeline layout"
    );

    const auto pipeline_of = [&](const shader& stage, const char* what) {
        return vk_must(
            device.createComputePipeline(
                nullptr, {.stage = stage.get_stage_info(), .layout = layout_}
            ),
            what
        );
    };
    sample_pipeline_    = pipeline_of(sample_shader_, "create direct sample pipeline");
    shade_pipeline_     = pipeline_of(shade_shader_, "create direct shade pipeline");
    denoise_pipeline_   = pipeline_of(denoise_shader_, "create direct denoise pipeline");
    reference_pipeline_ = pipeline_of(reference_shader_, "create direct reference pipeline");

    const std::array<vk::DescriptorSetLayout, history_count> set_copies{set_layout_, set_layout_};
    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = history_count,
            .pSetLayouts        = set_copies.data(),
        }),
        "allocate direct rays descriptor sets"
    );
    std::ranges::copy(allocated, sets_.begin());

    create_targets_();
}

direct_rays::~direct_rays() {
    const vk::Device device = context_->get_device();
    destroy_targets_();
    std::ignore = device.freeDescriptorSets(descriptor_pool_, sets_);
    device.destroyPipeline(reference_pipeline_);
    device.destroyPipeline(denoise_pipeline_);
    device.destroyPipeline(shade_pipeline_);
    device.destroyPipeline(sample_pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto direct_rays::resize(
    vk::Extent2D extent
) -> void {
    extent_ = extent;
    inputs_ = {};
    destroy_targets_();
    create_targets_();
}

auto direct_rays::bind_inputs(
    const direct_rays_inputs& inputs
) -> void {
    inputs_ = inputs;
    write_sets_();
}

auto direct_rays::advance() -> void {
    written_ = read_slot();
}

auto direct_rays::write_sets_() -> void {
    if (inputs_.depth == nullptr) {
        return;
    }

    constexpr auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr auto general   = vk::ImageLayout::eGeneral;

    const auto whole = [](const device_storage_buffer& source) {
        return vk::DescriptorBufferInfo{
            .buffer = source.get_buffer(), .offset = 0, .range = vk::WholeSize
        };
    };

    for (uint32 slot = 0; slot < history_count; ++slot) {
        const uint32 other = (slot + 1) % history_count;
        const std::array<vk::DescriptorImageInfo, sampled_bindings> sampled{{
            {sampler_, inputs_.depth, read_only},
            {sampler_, inputs_.normal, read_only},
            {sampler_, inputs_.motion, read_only},
            {sampler_, raw_.view, general},
            {sampler_, histories_[other].view, general},
            {sampler_, history_depths_[other].view, general},
            {sampler_, histories_[slot].view, general},
            {sampler_, history_depths_[slot].view, general},
        }};
        const std::array<vk::DescriptorImageInfo, image_bindings> stored{{
            {nullptr, raw_.view, general},
            {nullptr, histories_[slot].view, general},
            {nullptr, history_depths_[slot].view, general},
            {nullptr, light_.view, general},
        }};
        const std::array<vk::DescriptorBufferInfo, buffer_bindings> buffers{
            whole(*reservoirs_[other]),
            whole(*temporal_),
            whole(*reservoirs_[slot]),
            whole(*probes_),
        };

        const std::array writes{
            vk::WriteDescriptorSet{
                .dstSet          = sets_[slot],
                .dstBinding      = 0,
                .descriptorCount = sampled_bindings,
                .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo      = sampled.data(),
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[slot],
                .dstBinding      = image_first,
                .descriptorCount = image_bindings,
                .descriptorType  = vk::DescriptorType::eStorageImage,
                .pImageInfo      = stored.data(),
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[slot],
                .dstBinding      = buffer_first,
                .descriptorCount = buffer_bindings,
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = buffers.data(),
            },
        };
        context_->get_device().updateDescriptorSets(writes, nullptr);
    }
}

auto direct_rays::order_buffers_(
    vk::CommandBuffer cmd
) const -> void {
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite | vk::AccessFlagBits::eShaderRead,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
        },
        nullptr,
        nullptr
    );
}

auto direct_rays::run_(
    vk::CommandBuffer cmd,
    vk::Pipeline pipeline,
    const direct_rays_sets& sets,
    const direct_rays_push& push,
    vec2<uint32> cover
) const -> void {
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform,
         sets_[written_],
         sets.occupancy,
         sets.lights,
         sets.emitters,
         sets.candidates,
         sets.models},
        nullptr
    );
    cmd.pushConstants(
        layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(direct_rays_push), &push
    );
    cmd.dispatch(groups_of(cover.x), groups_of(cover.y), 1);
}

auto direct_rays::sample(
    vk::CommandBuffer cmd, const direct_rays_sets& sets, const direct_rays_push& push
) const -> void {
    order_buffers_(cmd);
    run_(cmd, sample_pipeline_, sets, push, direct_cells_of(extent_of(extent_)));
}

auto direct_rays::shade(
    vk::CommandBuffer cmd, const direct_rays_sets& sets, const direct_rays_push& push
) const -> void {
    order_buffers_(cmd);
    run_(cmd, shade_pipeline_, sets, push, direct_cells_of(extent_of(extent_)));
}

auto direct_rays::accumulate(
    vk::CommandBuffer cmd, const direct_rays_sets& sets, direct_rays_push push
) const -> void {
    push.extent.w &= ~direct_flags::spatial;
    run_(cmd, denoise_pipeline_, sets, push, extent_of(extent_));
}

auto direct_rays::settle(
    vk::CommandBuffer cmd, const direct_rays_sets& sets, direct_rays_push push
) const -> void {
    push.extent.w |= direct_flags::spatial;
    run_(cmd, denoise_pipeline_, sets, push, extent_of(extent_));
}

auto direct_rays::verify(
    vk::CommandBuffer cmd, const direct_rays_sets& sets, const direct_rays_push& push, uint32 frame
) -> void {
    const vec2<uint32> probes   = direct_probes_of(extent_of(extent_));
    const vk::DeviceSize length = vk::DeviceSize{probes.x} * probes.y * sizeof(gpu_direct_probe);
    auto& readback              = probe_readback_[frame];
    if (readback == nullptr || readback->get_size() < length) {
        if (readback != nullptr) {
            deletion_->retire(std::move(readback));
        }
        readback = std::make_unique<buffer>(
            *context_,
            length,
            vk::BufferUsageFlagBits::eTransferDst,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
    }

    order_buffers_(cmd);
    run_(cmd, reference_pipeline_, sets, push, probes);
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        },
        nullptr,
        nullptr
    );
    cmd.copyBuffer(probes_->get_buffer(), readback->get_buffer(), vk::BufferCopy{.size = length});
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eHost,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eHostRead,
        },
        nullptr,
        nullptr
    );
    probe_grid_[frame] = probes;
}

auto direct_rays::take_verified(
    uint32 frame
) -> std::optional<direct_verify_readback> {
    const vec2<uint32> probes = probe_grid_[frame];
    if (probes.x == 0 || probes.y == 0) {
        return std::nullopt;
    }
    probe_grid_[frame] = {};

    direct_verify_readback result{.probes = probes};
    result.items.resize(std::size_t{probes.x} * probes.y);
    probe_readback_[frame]->copy_to(
        result.items.data(), result.items.size() * sizeof(gpu_direct_probe)
    );
    return result;
}

auto direct_rays::create_targets_() -> void {
    constexpr vk::ImageUsageFlags usage =
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
    constexpr vk::ImageAspectFlags color = vk::ImageAspectFlagBits::eColor;

    const vec2<uint32> cells = direct_cells_of(extent_of(extent_));
    raw_ = make_render_target(*context_, vk::Extent2D{cells.x, cells.y}, raw_format, usage, color);
    for (uint32 slot = 0; slot < history_count; ++slot) {
        histories_[slot] = make_render_target(*context_, extent_, history_format, usage, color);
        history_depths_[slot] = make_render_target(*context_, extent_, depth_format, usage, color);
    }
    light_ = make_render_target(*context_, extent_, light_format, usage, color);

    const vk::DeviceSize reservoirs =
        vk::DeviceSize{cells.x} * cells.y * sizeof(gpu_light_reservoir);
    for (auto& buffer : reservoirs_) {
        buffer = std::make_unique<device_storage_buffer>(*context_, reservoirs);
    }
    temporal_ = std::make_unique<device_storage_buffer>(*context_, reservoirs);

    const vec2<uint32> probes = direct_probes_of(extent_of(extent_));
    probes_                   = std::make_unique<device_storage_buffer>(
        *context_, vk::DeviceSize{probes.x} * probes.y * sizeof(gpu_direct_probe)
    );
    write_sets_();
}

auto direct_rays::destroy_targets_() -> void {
    destroy_render_target(*context_, raw_);
    for (uint32 slot = 0; slot < history_count; ++slot) {
        destroy_render_target(*context_, histories_[slot]);
        destroy_render_target(*context_, history_depths_[slot]);
    }
    destroy_render_target(*context_, light_);
    for (auto& buffer : reservoirs_) {
        if (buffer != nullptr) {
            deletion_->retire(std::move(buffer));
        }
    }
    if (temporal_ != nullptr) {
        deletion_->retire(std::move(temporal_));
    }
    if (probes_ != nullptr) {
        deletion_->retire(std::move(probes_));
    }
}

}  // namespace vw::gfx
