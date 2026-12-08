module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr uint32 storage_first = voxel_rays::sampled_bindings;
constexpr uint32 binding_count = voxel_rays::sampled_bindings + voxel_rays::storage_bindings;

constexpr std::array<vec2i, 4> ambient_order{{{0, 0}, {1, 1}, {1, 0}, {0, 1}}};

auto groups_of(
    uint32 size
) -> uint32 {
    return (size + voxel_rays::group_size - 1) / voxel_rays::group_size;
}

}  // namespace

auto voxel_rays_flags(
    const ray_settings& settings, const ray_frame& frame
) -> uint32 {
    uint32 flags = 0;
    if (settings.sun_shadows) {
        flags |= ray_flags::sun;
        if (!frame.key_light_lit) {
            flags |= ray_flags::sun_idle;
        } else if (frame.sun_turned) {
            flags |= ray_flags::sun_fresh;
        }
    }
    if (settings.ambient_rays) {
        flags |= ray_flags::ambient;
    }
    if (settings.show_raw) {
        flags |= ray_flags::raw;
    }
    if (frame.fresh) {
        flags |= ray_flags::fresh;
    }
    return flags;
}

auto key_light_jumped(
    const std::optional<vec3f>& traced, vec3f toward
) -> bool {
    return !traced || (math::dot(*traced, toward) < key_light_jump_cos);
}

auto penumbra_spread(
    float32 disc_radius
) -> float32 {
    return 2.0F * std::tan(std::clamp(disc_radius, 0.0F, 0.5F));
}

auto voxel_rays_push_of(
    const ray_settings& settings, const ray_frame& frame, vec2<uint32> extent
) -> voxel_rays_push {
    const float32 frames =
        static_cast<float32>(std::clamp<uint32>(settings.history_frames, 1, most_history_frames));
    return voxel_rays_push{
        .extent = vec4<uint32>{extent.x, extent.y, frame.frame, voxel_rays_flags(settings, frame)},
        .light =
            vec4f{
                frame.toward_light.x,
                frame.toward_light.y,
                frame.toward_light.z,
                std::cos(std::clamp(settings.sun_disc_radius, 0.0F, 0.5F))
            },
        .reach = vec4f{
            std::max(settings.sun_reach, 0.0F),
            std::max(settings.ao_reach, 0.0F),
            frames,
            penumbra_spread(settings.sun_disc_radius)
        },
    };
}

auto sun_pairs_of(
    vec2<uint32> extent
) -> vec2<uint32> {
    return vec2<uint32>{(extent.x + 1) / 2, extent.y};
}

auto sun_traced_side(
    int32 row, uint32 frame
) -> uint32 {
    return (static_cast<uint32>(row) + frame) & 1U;
}

auto ambient_extent_of(
    vec2<uint32> extent
) -> vec2<uint32> {
    return vec2<uint32>{(extent.x + 1) / 2, (extent.y + 1) / 2};
}

auto ambient_pixel_of(
    vec2i cell, uint32 frame, vec2<uint32> extent
) -> vec2i {
    const vec2i shift = ambient_order[frame & 3U];
    return vec2i{
        std::min((cell.x * 2) + shift.x, static_cast<int32>(extent.x) - 1),
        std::min((cell.y * 2) + shift.y, static_cast<int32>(extent.y) - 1),
    };
}

auto extent_of(
    vk::Extent2D extent
) -> vec2<uint32> {
    return vec2<uint32>{extent.width, extent.height};
}

voxel_rays::voxel_rays(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout uniform_layout,
    vk::DescriptorSetLayout occupancy_layout,
    vk::DescriptorSetLayout models_layout,
    vk::DescriptorSetLayout light_map_layout,
    vk::Extent2D extent
)
    : context_(&context)
    , descriptor_pool_(descriptor_pool)
    , extent_(extent)
    , sun_shader_(context, "shaders/sun_rays.comp.spv", shader_type::COMPUTE)
    , ambient_shader_(context, "shaders/ao_rays.comp.spv", shader_type::COMPUTE)
    , denoise_shader_(context, "shaders/ray_denoise.comp.spv", shader_type::COMPUTE) {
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
        "create voxel rays sampler"
    );

    std::array<vk::DescriptorSetLayoutBinding, binding_count + 1> bindings{};
    bindings[tiles_binding] = {
        .binding         = tiles_binding,
        .descriptorType  = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags      = vk::ShaderStageFlagBits::eCompute,
    };
    for (uint32 binding = 0; binding < binding_count; ++binding) {
        bindings[binding] = {
            .binding         = binding,
            .descriptorType  = binding < storage_first ?
                 vk::DescriptorType::eCombinedImageSampler :
                 vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create voxel rays descriptor set layout"
    );

    const std::array set_layouts{
        uniform_layout, set_layout_, occupancy_layout, models_layout, light_map_layout
    };
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(voxel_rays_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create voxel rays pipeline layout"
    );

    const auto pipeline_of = [&](const shader& stage, const char* what) {
        return vk_must(
            device.createComputePipeline(
                nullptr, {.stage = stage.get_stage_info(), .layout = layout_}
            ),
            what
        );
    };
    sun_pipeline_     = pipeline_of(sun_shader_, "create sun rays pipeline");
    ambient_pipeline_ = pipeline_of(ambient_shader_, "create ambient rays pipeline");
    denoise_pipeline_ = pipeline_of(denoise_shader_, "create ray denoise pipeline");

    const std::array<vk::DescriptorSetLayout, history_count> layouts{set_layout_, set_layout_};
    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = history_count,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate voxel rays descriptor sets"
    );
    std::ranges::copy(allocated, sets_.begin());

    create_targets_();
}

voxel_rays::~voxel_rays() {
    const vk::Device device = context_->get_device();
    destroy_targets_();
    std::ignore = device.freeDescriptorSets(descriptor_pool_, sets_);
    device.destroyPipeline(denoise_pipeline_);
    device.destroyPipeline(ambient_pipeline_);
    device.destroyPipeline(sun_pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto voxel_rays::resize(
    vk::Extent2D extent
) -> void {
    extent_ = extent;
    inputs_ = {};
    destroy_targets_();
    create_targets_();
}

auto voxel_rays::bind_inputs(
    const voxel_rays_inputs& inputs
) -> void {
    inputs_ = inputs;
    write_sets_();
}

auto voxel_rays::advance() -> void {
    written_ = read_slot();
}

auto voxel_rays::write_sets_() -> void {
    if (inputs_.depth == nullptr || inputs_.local == nullptr || inputs_.samples == nullptr) {
        return;
    }

    constexpr auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr auto general   = vk::ImageLayout::eGeneral;

    for (uint32 slot = 0; slot < history_count; ++slot) {
        const uint32 other = (slot + 1) % history_count;
        const std::array<vk::DescriptorImageInfo, sampled_bindings> sampled{{
            {sampler_, inputs_.depth, read_only},
            {sampler_, inputs_.normal, read_only},
            {sampler_, inputs_.motion, read_only},
            {sampler_, traced_sun_.view, general},
            {sampler_, traced_ambient_.view, general},
            {sampler_, histories_[other].view, general},
            {sampler_, history_depths_[other].view, general},
            {sampler_, histories_[slot].view, general},
            {sampler_, history_depths_[slot].view, general},
            {sampler_, inputs_.local, general},
            {sampler_, local_histories_[other].view, general},
            {sampler_, local_histories_[slot].view, general},
            {sampler_, inputs_.samples, general},
        }};
        const std::array<vk::DescriptorImageInfo, storage_bindings> stored{{
            {nullptr, traced_sun_.view, general},
            {nullptr, traced_ambient_.view, general},
            {nullptr, histories_[slot].view, general},
            {nullptr, history_depths_[slot].view, general},
            {nullptr, light_.view, general},
            {nullptr, local_histories_[slot].view, general},
        }};
        const vk::DescriptorBufferInfo tiles{settle_tiles_->get_buffer(), 0, vk::WholeSize};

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
                .dstBinding      = storage_first,
                .descriptorCount = storage_bindings,
                .descriptorType  = vk::DescriptorType::eStorageImage,
                .pImageInfo      = stored.data(),
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[slot],
                .dstBinding      = tiles_binding,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = &tiles,
            },
        };
        context_->get_device().updateDescriptorSets(writes, nullptr);
    }
}

auto voxel_rays::run_(
    vk::CommandBuffer cmd,
    vk::Pipeline pipeline,
    const voxel_rays_sets& sets,
    const voxel_rays_push& push,
    vk::Extent2D cover
) const -> void {
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform, sets_[written_], sets.occupancy, sets.models, sets.light_map},
        nullptr
    );
    cmd.pushConstants(
        layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(voxel_rays_push), &push
    );
    cmd.dispatch(groups_of(cover.width), groups_of(cover.height), 1);
}

auto voxel_rays::trace_sun(
    vk::CommandBuffer cmd, const voxel_rays_sets& sets, const voxel_rays_push& push
) const -> void {
    const vec2<uint32> pairs = sun_pairs_of(extent_of(extent_));
    run_(cmd, sun_pipeline_, sets, push, vk::Extent2D{pairs.x, pairs.y});
}

auto voxel_rays::trace_ambient(
    vk::CommandBuffer cmd, const voxel_rays_sets& sets, const voxel_rays_push& push
) const -> void {
    const vec2<uint32> cells = ambient_extent_of(extent_of(extent_));
    run_(cmd, ambient_pipeline_, sets, push, vk::Extent2D{cells.x, cells.y});
}

auto voxel_rays::accumulate(
    vk::CommandBuffer cmd, const voxel_rays_sets& sets, voxel_rays_push push
) const -> void {
    push.extent.w &= ~ray_flags::spatial;
    const std::array<uint32, tile_header> empty{0, 1, 1, 0};
    cmd.updateBuffer(settle_tiles_->get_buffer(), 0, sizeof(empty), empty.data());
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
        },
        nullptr,
        nullptr
    );
    run_(cmd, denoise_pipeline_, sets, push, extent_);
}

auto voxel_rays::settle(
    vk::CommandBuffer cmd, const voxel_rays_sets& sets, voxel_rays_push push
) const -> void {
    push.extent.w |= ray_flags::spatial;
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eDrawIndirect | vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask =
                vk::AccessFlagBits::eIndirectCommandRead | vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, denoise_pipeline_);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform, sets_[written_], sets.occupancy, sets.models, sets.light_map},
        nullptr
    );
    cmd.pushConstants(
        layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(voxel_rays_push), &push
    );
    cmd.dispatchIndirect(settle_tiles_->get_buffer(), 0);
}

auto voxel_rays::create_targets_() -> void {
    constexpr vk::ImageUsageFlags usage =
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
    constexpr vk::ImageAspectFlags color = vk::ImageAspectFlagBits::eColor;

    traced_sun_              = make_render_target(*context_, extent_, sun_format, usage, color);
    const vec2<uint32> cells = ambient_extent_of(extent_of(extent_));
    traced_ambient_ =
        make_render_target(*context_, vk::Extent2D{cells.x, cells.y}, ambient_format, usage, color);
    for (uint32 slot = 0; slot < history_count; ++slot) {
        histories_[slot] = make_render_target(*context_, extent_, history_format, usage, color);
        history_depths_[slot] = make_render_target(*context_, extent_, depth_format, usage, color);
        local_histories_[slot] = make_render_target(*context_, extent_, history_format, usage, color);
    }
    light_ = make_render_target(*context_, extent_, light_format, usage, color);

    const uint32 tiles = groups_of(extent_.width) * groups_of(extent_.height);
    settle_tiles_      = std::make_unique<device_storage_buffer>(
        *context_,
        static_cast<vk::DeviceSize>(tile_header + tiles) * sizeof(uint32),
        vk::BufferUsageFlagBits::eIndirectBuffer
    );
    write_sets_();
}

auto voxel_rays::destroy_targets_() -> void {
    destroy_render_target(*context_, traced_sun_);
    destroy_render_target(*context_, traced_ambient_);
    for (uint32 slot = 0; slot < history_count; ++slot) {
        destroy_render_target(*context_, histories_[slot]);
        destroy_render_target(*context_, history_depths_[slot]);
        destroy_render_target(*context_, local_histories_[slot]);
    }
    destroy_render_target(*context_, light_);
    settle_tiles_.reset();
}

}  // namespace vw::gfx
