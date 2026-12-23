module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr uint32 resolved_binding = temporal_aa::sampled_inputs;

}  // namespace

auto halton(
    uint32 index, uint32 base
) -> float32 {
    float32 fraction = 1.0F;
    float32 result   = 0.0F;
    while (index > 0) {
        fraction /= static_cast<float32>(base);
        result += fraction * static_cast<float32>(index % base);
        index /= base;
    }
    return result;
}

auto halton_jitter(
    uint64 frame
) -> vec2f {
    const auto phase = static_cast<uint32>(frame % halton_phase_count) + 1;
    return vec2f{halton(phase, 2) - 0.5F, halton(phase, 3) - 0.5F};
}

temporal_aa::temporal_aa(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout uniform_layout,
    vk::Extent2D extent,
    vk::Extent2D source
)
    : context_(&context)
    , descriptor_pool_(descriptor_pool)
    , extent_(extent)
    , source_(source)
    , compute_(context, "shaders/taa.comp.spv", shader_type::COMPUTE) {
    const vk::Device device = context_->get_device();

    sampler_ = vk_must(
        device.createSampler({
            .magFilter    = vk::Filter::eLinear,
            .minFilter    = vk::Filter::eLinear,
            .mipmapMode   = vk::SamplerMipmapMode::eNearest,
            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        }),
        "create taa sampler"
    );

    std::array<vk::DescriptorSetLayoutBinding, sampled_inputs + storage_outputs> bindings{};
    for (uint32 binding = 0; binding < bindings.size(); ++binding) {
        bindings[binding] = {
            .binding         = binding,
            .descriptorType  = binding < sampled_inputs ?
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
        "create taa descriptor set layout"
    );

    const std::array set_layouts{uniform_layout, set_layout_};
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(taa_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create taa pipeline layout"
    );

    pipeline_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = compute_.get_stage_info(), .layout = layout_}
        ),
        "create taa pipeline"
    );

    const std::array<vk::DescriptorSetLayout, history_count> layouts{set_layout_, set_layout_};
    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = history_count,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate taa descriptor sets"
    );
    std::ranges::copy(allocated, sets_.begin());

    create_histories_();
}

temporal_aa::~temporal_aa() {
    const vk::Device device = context_->get_device();
    destroy_histories_();
    std::ignore = device.freeDescriptorSets(descriptor_pool_, sets_);
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto temporal_aa::resize(
    vk::Extent2D extent, vk::Extent2D source
) -> void {
    extent_ = extent;
    source_ = source;
    destroy_histories_();
    create_histories_();
}

auto temporal_aa::bind_inputs(
    const taa_inputs& inputs
) -> void {
    for (uint32 slot = 0; slot < history_count; ++slot) {
        const uint32 other = (slot + 1) % history_count;
        const std::array<vk::DescriptorImageInfo, sampled_inputs> sampled{{
            {sampler_, inputs.lit, vk::ImageLayout::eShaderReadOnlyOptimal},
            {sampler_, inputs.depth, vk::ImageLayout::eShaderReadOnlyOptimal},
            {sampler_, inputs.motion, vk::ImageLayout::eShaderReadOnlyOptimal},
            {sampler_, histories_[other].view, vk::ImageLayout::eShaderReadOnlyOptimal},
        }};
        const std::array<vk::DescriptorImageInfo, storage_outputs> stored{{
            {nullptr, inputs.resolved, vk::ImageLayout::eGeneral},
            {nullptr, histories_[slot].view, vk::ImageLayout::eGeneral},
        }};

        const std::array writes{
            vk::WriteDescriptorSet{
                .dstSet          = sets_[slot],
                .dstBinding      = 0,
                .descriptorCount = sampled_inputs,
                .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo      = sampled.data(),
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[slot],
                .dstBinding      = resolved_binding,
                .descriptorCount = storage_outputs,
                .descriptorType  = vk::DescriptorType::eStorageImage,
                .pImageInfo      = stored.data(),
            },
        };
        context_->get_device().updateDescriptorSets(writes, nullptr);
    }
}

auto temporal_aa::advance() -> void {
    written_ = read_slot();
}

auto temporal_aa::dispatch(
    vk::CommandBuffer cmd, vk::DescriptorSet uniform, const taa_settings& settings, bool fresh
) -> void {
    const taa_push push{
        .extent = vec4<uint32>{extent_.width, extent_.height, fresh ? 1U : 0U, 0U},
        .params = vec4f{std::clamp(settings.history_weight, 0.0F, 0.99F), 0.0F, 0.0F, 0.0F},
        .source = vec4<uint32>{source_.width, source_.height, source_ != extent_ ? 1U : 0U, 0U},
    };

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline_);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute, layout_, 0, {uniform, sets_[written_]}, nullptr
    );
    cmd.pushConstants(layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(taa_push), &push);

    const uint32 groups_x = (extent_.width + group_width - 1) / group_width;
    const uint32 groups_y = (extent_.height + group_height - 1) / group_height;
    cmd.dispatch(groups_x, groups_y, 1);
}

auto temporal_aa::create_histories_() -> void {
    constexpr vk::ImageUsageFlags usage =
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
    for (render_target& target : histories_) {
        target = make_render_target(
            *context_, extent_, history_format, usage, vk::ImageAspectFlagBits::eColor
        );
    }
}

auto temporal_aa::destroy_histories_() -> void {
    for (render_target& target : histories_) {
        destroy_render_target(*context_, target);
    }
}

}  // namespace vw::gfx
