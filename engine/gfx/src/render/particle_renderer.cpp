module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world;
import :vk;

namespace vw::gfx {

namespace {

constexpr uint32 initial_instances = 1024;
constexpr uint32 vertices_per_cube = 36;

}  // namespace

particle_renderer::particle_renderer(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    const target_formats& targets,
    const lit_pass_layouts& layouts,
    const vk::PipelineShaderStageCreateInfo& fragment_stage
)
    : context_(&context), descriptor_pool_(descriptor_pool) {
    vertex_shader_ =
        std::make_unique<shader>(*context_, "shaders/particle.vert.spv", shader_type::VERTEX);

    const vk::DescriptorSetLayoutBinding binding{
        .binding         = 0,
        .descriptorType  = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags      = vk::ShaderStageFlagBits::eVertex,
    };
    set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout(
            {.bindingCount = 1, .pBindings = &binding}
        ),
        "create particle descriptor set layout"
    );

    create_pipeline_(targets, layouts, fragment_stage);

    std::array<vk::DescriptorSetLayout, frames_in_flight> set_layouts{};
    set_layouts.fill(set_layout_);
    const auto sets = vk_must(
        context_->get_device().allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = set_layouts.data(),
        }),
        "allocate particle descriptor sets"
    );
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        frames_[frame].set = sets[frame];
        ensure_capacity_(frames_[frame], initial_instances);
    }
}

particle_renderer::~particle_renderer() {
    const vk::Device device = context_->get_device();
    for (auto& frame : frames_) {
        if (frame.set != nullptr) {
            static_cast<void>(device.freeDescriptorSets(descriptor_pool_, frame.set));
        }
    }
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(pipeline_layout_);
    device.destroyDescriptorSetLayout(set_layout_);
}

auto particle_renderer::create_pipeline_(
    const target_formats& targets,
    const lit_pass_layouts& layouts,
    const vk::PipelineShaderStageCreateInfo& fragment_stage
) -> void {
    const std::array<vk::DescriptorSetLayout, 4> set_layouts{
        layouts.uniform, set_layout_, layouts.palette, layouts.occupancy
    };
    pipeline_layout_ = vk_must(
        context_->get_device().createPipelineLayout({
            .setLayoutCount = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts    = set_layouts.data(),
        }),
        "create particle pipeline layout"
    );

    const std::array stages{vertex_shader_->get_stage_info(), fragment_stage};

    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
        .topology = vk::PrimitiveTopology::eTriangleList,
    };
    const vk::PipelineViewportStateCreateInfo viewport_state{
        .viewportCount = 1,
        .scissorCount  = 1,
    };
    const std::array dynamic_states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<uint32>(dynamic_states.size()),
        .pDynamicStates    = dynamic_states.data(),
    };
    const vk::PipelineRasterizationStateCreateInfo rasterizer{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode    = vk::CullModeFlagBits::eBack,
        .frontFace   = vk::FrontFace::eCounterClockwise,
        .lineWidth   = 1.0F,
    };
    const vk::PipelineMultisampleStateCreateInfo multisampling{
        .rasterizationSamples = targets.samples,
    };
    const std::array blend_attachments = targets.opaque_blends();
    const vk::PipelineColorBlendStateCreateInfo color_blending{
        .attachmentCount = targets.color_count,
        .pAttachments    = blend_attachments.data(),
    };
    const vk::PipelineDepthStencilStateCreateInfo depth_stencil{
        .depthTestEnable  = vk::True,
        .depthWriteEnable = vk::True,
        .depthCompareOp   = vk::CompareOp::eGreater,
    };

    const vk::PipelineRenderingCreateInfo rendering = targets.rendering_info();
    pipeline_                                       = vk_must(
        context_->get_device().createGraphicsPipeline(
            nullptr,
            {
                                                      .pNext               = &rendering,
                                                      .stageCount          = static_cast<uint32>(stages.size()),
                                                      .pStages             = stages.data(),
                                                      .pVertexInputState   = &vertex_input,
                                                      .pInputAssemblyState = &input_assembly,
                                                      .pViewportState      = &viewport_state,
                                                      .pRasterizationState = &rasterizer,
                                                      .pMultisampleState   = &multisampling,
                                                      .pDepthStencilState  = &depth_stencil,
                                                      .pColorBlendState    = &color_blending,
                                                      .pDynamicState       = &dynamic_state,
                                                      .layout              = pipeline_layout_,
            }
        ),
        "create particle pipeline"
    );
}

auto particle_renderer::ensure_capacity_(
    frame_buffers& buffers, uint32 instances
) -> void {
    if (buffers.instances != nullptr && instances <= buffers.capacity) {
        return;
    }
    uint32 capacity = std::max(buffers.capacity, initial_instances);
    while (capacity < instances) {
        capacity *= 2;
    }
    buffers.instances = std::make_unique<storage_buffer>(
        *context_, static_cast<vk::DeviceSize>(capacity) * sizeof(particle_instance)
    );
    buffers.capacity = capacity;

    const vk::DescriptorBufferInfo info{
        .buffer = buffers.instances->get_buffer(), .offset = 0, .range = vk::WholeSize
    };
    const vk::WriteDescriptorSet write{
        .dstSet          = buffers.set,
        .dstBinding      = 0,
        .descriptorCount = 1,
        .descriptorType  = vk::DescriptorType::eStorageBuffer,
        .pBufferInfo     = &info,
    };
    context_->get_device().updateDescriptorSets(write, nullptr);
}

auto particle_renderer::prepare(
    const gfx::particle_pool& pool, std::span<const particle_instance> cells, uint32 frame
) -> void {
    const uint32 slots = pool.slot_count();
    stats_.instances   = 0;
    stats_.cells       = static_cast<uint32>(cells.size());
    if (slots == 0 && cells.empty() && warming_frames_left_ == 0) {
        return;
    }
    frame_buffers& buffers = frames_[frame];
    ensure_capacity_(buffers, std::max(slots, 1U) + stats_.cells);
    auto* shown    = static_cast<particle_instance*>(buffers.instances->map());
    uint32 written = 0;
    shown_before_.resize(slots, vec4f{0.0F, 0.0F, 0.0F, -1.0F});
    for (uint32 slot = 0; slot < slots; ++slot) {
        if (!pool.is_alive(slot)) {
            shown_before_[slot].w = -1.0F;
            continue;
        }
        const vec3f& at     = pool.position(slot);
        const float32 age   = pool.age(slot);
        vec4f& before       = shown_before_[slot];
        const bool carried  = before.w >= 0.0F && before.w <= age;
        const vec4f earlier = carried ? before : vec4f{at.x, at.y, at.z, age};
        shown[written++]    = {
               .place    = {at.x, at.y, at.z, pool.shown_size(slot)},
               .look     = {static_cast<float32>(pool.look(slot).value), pool.glow(slot), 0.0F, 0.0F},
               .previous = {earlier.x, earlier.y, earlier.z, 0.0F},
        };
        before = vec4f{at.x, at.y, at.z, age};
    }
    if (written == 0 && warming_frames_left_ > 0) {
        --warming_frames_left_;
        shown[written++] = {};
    }
    stats_.instances = written;
    std::copy(cells.begin(), cells.end(), shown + written);
}

auto particle_renderer::draw(
    vk::CommandBuffer cmd, uint32 frame, const lit_pass_sets& sets
) -> void {
    if (stats_.instances == 0 && stats_.cells == 0) {
        return;
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline_);
    const std::array bound{sets.uniform, frames_[frame].set, sets.palette, sets.occupancy};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline_layout_, 0, bound, nullptr);
    if (stats_.instances) {
        cmd.draw(vertices_per_cube, stats_.instances, 0, 0);
    }
    if (stats_.cells) {
        cmd.draw(vertices_per_cube, stats_.cells, 0, stats_.instances);
    }
}

}  // namespace vw::gfx
