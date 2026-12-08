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
    , shader_(context, "shaders/point_lights.comp.spv", shader_type::COMPUTE) {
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

    const std::array<vk::DescriptorSetLayoutBinding, sampled_bindings + 1> bindings{{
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
    }};
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create point lights layout"
    );

    const std::array set_layouts{
        layouts.uniform, set_layout_, layouts.tiles, layouts.occupancy, layouts.models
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

    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = 1,
            .pSetLayouts        = &set_layout_,
        }),
        "allocate point lights descriptor set"
    );
    set_ = allocated.front();

    light_ = make_render_target(
        *context_,
        extent_,
        light_format,
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
        vk::ImageAspectFlagBits::eColor
    );
}

point_lights::~point_lights() {
    const vk::Device device = context_->get_device();
    destroy_render_target(*context_, light_);
    std::ignore = device.freeDescriptorSets(descriptor_pool_, set_);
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
    destroy_render_target(*context_, light_);
    light_ = make_render_target(
        *context_,
        extent_,
        light_format,
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
        vk::ImageAspectFlagBits::eColor
    );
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
    const vk::DescriptorImageInfo stored{nullptr, light_.view, vk::ImageLayout::eGeneral};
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
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .pImageInfo      = &stored,
        },
    };
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto point_lights::record(
    vk::CommandBuffer cmd, const point_lights_sets& sets, const light_tiles_push& push
) const -> void {
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline_);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform, set_, sets.tiles, sets.occupancy, sets.models},
        nullptr
    );
    cmd.pushConstants(
        layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(light_tiles_push), &push
    );
    cmd.dispatch(
        (push.extent.x + group_size - 1) / group_size,
        (push.extent.y + group_size - 1) / group_size,
        1
    );
}

}  // namespace vw::gfx
