module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {

point_lights::point_lights(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    const point_lights_layouts& layouts,
    vk::Extent2D extent
)
    : context_(&context)
    , descriptor_pool_(descriptor_pool)
    , extent_(extent)
    , shader_(context, "shaders/point_lights.comp.spv", shader_type::COMPUTE)
    , resolve_shader_(context, "shaders/point_resolve.comp.spv", shader_type::COMPUTE) {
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
        "create point lights sampler"
    );

    const std::array<vk::DescriptorSetLayoutBinding, sampled_bindings + storage_bindings> bindings{{
        {
            .binding         = 0,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding         = 1,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding         = 2,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding         = 3,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding         = 4,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
    }};
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create point lights layout"
    );

    const std::array set_layouts{
        layouts.uniform, set_layout_, layouts.tiles, layouts.occupancy, layouts.models, layouts.shadows
    };
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(light_tiles_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create point lights pipeline layout"
    );
    pipeline_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = shader_.get_stage_info(), .layout = layout_}
        ),
        "create point lights pipeline"
    );
    resolve_pipeline_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = resolve_shader_.get_stage_info(), .layout = layout_}
        ),
        "create point resolve pipeline"
    );

    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = 1,
            .pSetLayouts        = &set_layout_,
        }),
        "allocate point lights descriptor set"
    );
    set_ = allocated.front();
    make_targets_();
}

point_lights::~point_lights() {
    const vk::Device device = context_->get_device();
    destroy_targets_();
    std::ignore = device.freeDescriptorSets(descriptor_pool_, set_);
    device.destroyPipeline(resolve_pipeline_);
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto point_lights::resize(
    vk::Extent2D extent
) -> void {
    extent_ = extent;
    depth_  = nullptr;
    normal_ = nullptr;
    destroy_targets_();
    make_targets_();
}

auto point_lights::make_targets_() -> void {
    constexpr auto usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
    light_               = make_render_target(
        *context_, extent_, light_format, usage, vk::ImageAspectFlagBits::eColor
    );
    const vk::Extent2D cells{
        .width  = (extent_.width + visibility_scale - 1) / visibility_scale,
        .height = (extent_.height + visibility_scale - 1) / visibility_scale,
    };
    visibility_ = make_render_target(
        *context_,
        cells,
        light_format,
        vk::ImageUsageFlagBits::eStorage,
        vk::ImageAspectFlagBits::eColor
    );
    samples_ = make_render_target(
        *context_, extent_, samples_format, usage, vk::ImageAspectFlagBits::eColor
    );
}

auto point_lights::destroy_targets_() -> void {
    destroy_render_target(*context_, samples_);
    destroy_render_target(*context_, visibility_);
    destroy_render_target(*context_, light_);
}

auto point_lights::bind_inputs(
    vk::ImageView depth, vk::ImageView normal
) -> void {
    depth_  = depth;
    normal_ = normal;
    write_set_();
}

auto point_lights::write_set_() -> void {
    if (depth_ == nullptr || normal_ == nullptr) {
        return;
    }
    constexpr auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    const std::array<vk::DescriptorImageInfo, sampled_bindings> sampled{{
        {sampler_, depth_, read_only},
        {sampler_, normal_, read_only},
    }};
    const std::array<vk::DescriptorImageInfo, storage_bindings> stored{{
        {nullptr, light_.view, vk::ImageLayout::eGeneral},
        {nullptr, visibility_.view, vk::ImageLayout::eGeneral},
        {nullptr, samples_.view, vk::ImageLayout::eGeneral},
    }};
    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet          = set_,
            .dstBinding      = 0,
            .descriptorCount = sampled_bindings,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo      = sampled.data(),
        },
        vk::WriteDescriptorSet{
            .dstSet          = set_,
            .dstBinding      = sampled_bindings,
            .descriptorCount = storage_bindings,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .pImageInfo      = stored.data(),
        },
    };
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto point_lights::bind_(
    vk::CommandBuffer cmd,
    vk::Pipeline pipeline,
    const point_lights_sets& sets,
    const light_tiles_push& push
) const -> void {
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform, set_, sets.tiles, sets.occupancy, sets.models, sets.shadows},
        nullptr
    );
    cmd.pushConstants(
        layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(light_tiles_push), &push
    );
}

auto point_sampled_block(
    uint32 every
) -> vec2<uint32> {
    return vec2<uint32>{every >= 2 ? 2U : 1U, every >= 4 ? 2U : 1U};
}

auto point_sampled_at(
    vec2i pixel, uint32 frame, uint32 every
) -> bool {
    constexpr std::array<uint32, 4> order{0, 2, 3, 1};
    const uint32 slot =
        order[static_cast<uint32>(pixel.x & 1) + (static_cast<uint32>(pixel.y & 1) * 2U)];
    return ((slot * every) >> 2U) == (frame % every);
}

auto point_lights::record_trace(
    vk::CommandBuffer cmd, const point_lights_sets& sets, const light_tiles_push& push
) const -> void {
    bind_(cmd, pipeline_, sets, push);
    const uint32 scale       = std::max(push.lights.z, 1U);
    const vec2<uint32> block = push.lights.w != 0 ? point_sampled_block(push.shadow.w)
                                                  : vec2<uint32>{scale, scale};
    const uint32 cells_x     = (push.extent.x + block.x - 1) / block.x;
    const uint32 cells_y     = (push.extent.y + block.y - 1) / block.y;
    cmd.dispatch(
        (cells_x + group_size - 1) / group_size, (cells_y + group_size - 1) / group_size, 1
    );
}

auto point_lights::record_resolve(
    vk::CommandBuffer cmd, const point_lights_sets& sets, const light_tiles_push& push
) const -> void {
    if (push.lights.z <= 1) {
        return;
    }
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );
    bind_(cmd, resolve_pipeline_, sets, push);
    cmd.dispatch(push.extent.z, (push.extent.y + light_tile_size - 1) / light_tile_size, 1);
}

}  // namespace vw::gfx
