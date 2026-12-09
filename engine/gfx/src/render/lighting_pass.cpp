module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr uint32 scene_binding = lighting_pass::sampled_inputs;
constexpr uint32 rays_binding  = scene_binding + lighting_pass::storage_inputs;

}  // namespace

lighting_pass::lighting_pass(
    vulkan_context& context, vk::DescriptorPool descriptor_pool, const lighting_layouts& layouts
)
    : context_(&context)
    , descriptor_pool_(descriptor_pool)
    , compute_(context, "shaders/lighting.comp.spv", shader_type::COMPUTE) {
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
        "create lighting sampler"
    );

    std::array<
        vk::DescriptorSetLayoutBinding,
        lighting_pass::sampled_inputs + lighting_pass::storage_inputs + lighting_pass::ray_inputs>
        bindings{};
    for (uint32 binding = 0; binding < lighting_pass::sampled_inputs; ++binding) {
        bindings[binding] = {
            .binding         = binding,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    bindings[scene_binding] = {
        .binding         = scene_binding,
        .descriptorType  = vk::DescriptorType::eStorageImage,
        .descriptorCount = 1,
        .stageFlags      = vk::ShaderStageFlagBits::eCompute,
    };
    for (uint32 input = 0; input < lighting_pass::ray_inputs; ++input) {
        bindings[rays_binding + input] = {
            .binding         = rays_binding + input,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create lighting descriptor set layout"
    );

    const std::array set_layouts{
        layouts.uniform,
        set_layout_,
        layouts.occupancy,
        layouts.lights,
        layouts.emitters,
        layouts.candidates,
        layouts.light_map,
        layouts.sun_map,
    };
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(lighting_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create lighting pipeline layout"
    );

    pipeline_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = compute_.get_stage_info(), .layout = layout_}
        ),
        "create lighting pipeline"
    );

    set_ =
        vk_must(
            device.allocateDescriptorSets({
                .descriptorPool     = descriptor_pool_,
                .descriptorSetCount = 1,
                .pSetLayouts        = &set_layout_,
            }),
            "allocate lighting descriptor set"
        )
            .front();
}

lighting_pass::~lighting_pass() {
    const vk::Device device = context_->get_device();
    std::ignore             = device.freeDescriptorSets(descriptor_pool_, set_);
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto lighting_pass::bind_inputs(
    const lighting_inputs& inputs
) -> void {
    const std::array<vk::DescriptorImageInfo, lighting_pass::sampled_inputs> sampled{{
        {sampler_, inputs.albedo, vk::ImageLayout::eShaderReadOnlyOptimal},
        {sampler_, inputs.normal, vk::ImageLayout::eShaderReadOnlyOptimal},
        {sampler_, inputs.shading, vk::ImageLayout::eShaderReadOnlyOptimal},
        {sampler_, inputs.motion, vk::ImageLayout::eShaderReadOnlyOptimal},
        {sampler_, inputs.depth, vk::ImageLayout::eShaderReadOnlyOptimal},
    }};
    const vk::DescriptorImageInfo scene{nullptr, inputs.lit, vk::ImageLayout::eGeneral};
    const std::array<vk::DescriptorImageInfo, lighting_pass::ray_inputs> rays{{
        {sampler_, inputs.rays, vk::ImageLayout::eGeneral},
        {sampler_, inputs.direct, vk::ImageLayout::eGeneral},
        {sampler_, inputs.point, vk::ImageLayout::eGeneral},
    }};

    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet          = set_,
            .dstBinding      = 0,
            .descriptorCount = lighting_pass::sampled_inputs,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo      = sampled.data(),
        },
        vk::WriteDescriptorSet{
            .dstSet          = set_,
            .dstBinding      = scene_binding,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .pImageInfo      = &scene,
        },
        vk::WriteDescriptorSet{
            .dstSet          = set_,
            .dstBinding      = rays_binding,
            .descriptorCount = lighting_pass::ray_inputs,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo      = rays.data(),
        },
    };
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto lighting_pass::dispatch(
    vk::CommandBuffer cmd, const lighting_sets& sets, const lighting_push& push
) const -> void {
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline_);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform,
         set_,
         sets.occupancy,
         sets.lights,
         sets.emitters,
         sets.candidates,
         sets.light_map,
         sets.sun_map},
        nullptr
    );
    cmd.pushConstants(layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(lighting_push), &push);

    const uint32 groups_x = (push.extent.x + group_size - 1) / group_size;
    const uint32 groups_y = (push.extent.y + group_size - 1) / group_size;
    cmd.dispatch(groups_x, groups_y, 1);
}

}  // namespace vw::gfx
