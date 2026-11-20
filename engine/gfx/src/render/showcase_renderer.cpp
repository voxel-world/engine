module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import :vk;
import :render.showcase_renderer;

namespace vw::gfx {

namespace {

constexpr vk::Format color_format              = vk::Format::eR8G8B8A8Srgb;
constexpr vk::Format depth_format              = vk::Format::eD16Unorm;
constexpr vk::SampleCountFlagBits sample_count = vk::SampleCountFlagBits::e4;
constexpr uint32 frames_until_unused           = static_cast<uint32>(frames_in_flight) + 1;
constexpr uint32 first_quad_capacity           = 4096;
constexpr uint32 first_piece_capacity          = 64;
constexpr uint32 indices_per_quad              = 6;
constexpr uint32 vertices_per_quad             = 4;
constexpr vk::MemoryPropertyFlags host_memory =
    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;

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

    throw std::runtime_error("no memory type fits the showcase target");
}

auto linear_from_display(
    uint8 channel
) -> float32 {
    const float32 shown = static_cast<float32>(channel) / 255.0f;
    return shown <= 0.04045f ? shown / 12.92f : std::pow((shown + 0.055f) / 1.055f, 2.4f);
}

auto mesh_key_of(
    vw::content::model_identity identity
) -> uint64 {
    return (static_cast<uint64>(identity.index) << 32U) | identity.generation;
}

}  // namespace

showcase_renderer::showcase_renderer(
    vulkan_context& context, const voxel_catalog& catalog, vk::Extent2D extent
)
    : context_(&context)
    , catalog_(&catalog)
    , vertex_shader_(context, "shaders/showcase.vert.spv", shader_type::VERTEX)
    , fragment_shader_(context, "shaders/showcase.frag.spv", shader_type::FRAGMENT)
    , extent_(extent) {
    fill_tables_(catalog);
    create_layouts_();
    create_pass_();
    create_pipeline_();
    create_target_();
}

showcase_renderer::~showcase_renderer() {
    const vk::Device device = context_->get_device();

    destroy_target_();
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroyDescriptorPool(pool_);
    device.destroyRenderPass(pass_);
}

auto showcase_renderer::fill_tables_(
    const voxel_catalog& catalog
) -> void {
    std::vector<vec4f> colors;
    for (const color_def& type : catalog.colors.all()) {
        const color clr = type.value;
        colors.push_back(
            {linear_from_display(clr.r()),
             linear_from_display(clr.g()),
             linear_from_display(clr.b()),
             1.0f}
        );
    }
    if (colors.empty()) {
        colors.push_back({1.0f, 1.0f, 1.0f, 1.0f});
    }

    std::vector<vec4f> looks;
    for (const material_def& row : catalog.materials.all()) {
        looks.push_back(palette_material_of(catalog, row.id));
    }
    if (looks.empty()) {
        looks.push_back({0.0f, 0.0f, 0.0f, 0.0f});
    }

    const auto stored = [&](const std::vector<vec4f>& rows) {
        const vk::DeviceSize bytes = rows.size() * sizeof(vec4f);
        auto made                  = std::make_unique<buffer>(
            *context_, bytes, vk::BufferUsageFlagBits::eStorageBuffer, host_memory
        );
        made->copy_from(rows.data(), bytes);
        return made;
    };
    palette_   = stored(colors);
    materials_ = stored(looks);
}

auto showcase_renderer::create_layouts_() -> void {
    const vk::Device device = context_->get_device();

    const vk::DescriptorPoolSize pool_size{
        vk::DescriptorType::eStorageBuffer, static_cast<uint32>(frames_in_flight) * 4
    };

    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes    = &pool_size;
    pool_info.maxSets       = static_cast<uint32>(frames_in_flight);

    pool_ = vk_must(device.createDescriptorPool(pool_info), "create showcase descriptor pool");

    std::array<vk::DescriptorSetLayoutBinding, 4> bindings{};
    for (uint32 index = 0; index < bindings.size(); ++index) {
        bindings[index].binding         = index;
        bindings[index].descriptorType  = vk::DescriptorType::eStorageBuffer;
        bindings[index].descriptorCount = 1;
        bindings[index].stageFlags      = vk::ShaderStageFlagBits::eVertex;
    }

    set_layout_ = vk_must(
        device.createDescriptorSetLayout(
            {.bindingCount = static_cast<uint32>(bindings.size()), .pBindings = bindings.data()}
        ),
        "create showcase set layout"
    );

    vk::PushConstantRange push{};
    push.offset     = 0;
    push.size       = sizeof(showcase_push_constants);
    push.stageFlags = vk::ShaderStageFlagBits::eVertex;

    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setLayoutCount         = 1;
    layout_info.pSetLayouts            = &set_layout_;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges    = &push;

    layout_ = vk_must(device.createPipelineLayout(layout_info), "create showcase pipeline layout");
}

auto showcase_renderer::create_pass_() -> void {
    vk::AttachmentDescription sampled{};
    sampled.format         = color_format;
    sampled.samples        = sample_count;
    sampled.loadOp         = vk::AttachmentLoadOp::eClear;
    sampled.storeOp        = vk::AttachmentStoreOp::eDontCare;
    sampled.stencilLoadOp  = vk::AttachmentLoadOp::eDontCare;
    sampled.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    sampled.initialLayout  = vk::ImageLayout::eUndefined;
    sampled.finalLayout    = vk::ImageLayout::eColorAttachmentOptimal;

    vk::AttachmentDescription color{};
    color.format         = color_format;
    color.samples        = vk::SampleCountFlagBits::e1;
    color.loadOp         = vk::AttachmentLoadOp::eDontCare;
    color.storeOp        = vk::AttachmentStoreOp::eStore;
    color.stencilLoadOp  = vk::AttachmentLoadOp::eDontCare;
    color.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    color.initialLayout  = vk::ImageLayout::eUndefined;
    color.finalLayout    = vk::ImageLayout::eShaderReadOnlyOptimal;

    vk::AttachmentDescription depth{};
    depth.format         = depth_format;
    depth.samples        = sample_count;
    depth.loadOp         = vk::AttachmentLoadOp::eClear;
    depth.storeOp        = vk::AttachmentStoreOp::eDontCare;
    depth.stencilLoadOp  = vk::AttachmentLoadOp::eDontCare;
    depth.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    depth.initialLayout  = vk::ImageLayout::eUndefined;
    depth.finalLayout    = vk::ImageLayout::eDepthStencilAttachmentOptimal;

    const vk::AttachmentReference sampled_ref{0, vk::ImageLayout::eColorAttachmentOptimal};
    const vk::AttachmentReference depth_ref{1, vk::ImageLayout::eDepthStencilAttachmentOptimal};
    const vk::AttachmentReference color_ref{2, vk::ImageLayout::eColorAttachmentOptimal};

    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint       = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount    = 1;
    subpass.pColorAttachments       = &sampled_ref;
    subpass.pResolveAttachments     = &color_ref;
    subpass.pDepthStencilAttachment = &depth_ref;

    vk::SubpassDependency before{};
    before.srcSubpass   = vk::SubpassExternal;
    before.dstSubpass   = 0;
    before.srcStageMask = vk::PipelineStageFlagBits::eFragmentShader;
    before.dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
        vk::PipelineStageFlagBits::eEarlyFragmentTests;
    before.srcAccessMask = vk::AccessFlagBits::eShaderRead;
    before.dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite |
        vk::AccessFlagBits::eDepthStencilAttachmentWrite;

    vk::SubpassDependency after{};
    after.srcSubpass    = 0;
    after.dstSubpass    = vk::SubpassExternal;
    after.srcStageMask  = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    after.dstStageMask  = vk::PipelineStageFlagBits::eFragmentShader;
    after.srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;
    after.dstAccessMask = vk::AccessFlagBits::eShaderRead;

    const std::array attachments{sampled, depth, color};
    const std::array dependencies{before, after};

    vk::RenderPassCreateInfo info{};
    info.attachmentCount = static_cast<uint32>(attachments.size());
    info.pAttachments    = attachments.data();
    info.subpassCount    = 1;
    info.pSubpasses      = &subpass;
    info.dependencyCount = static_cast<uint32>(dependencies.size());
    info.pDependencies   = dependencies.data();

    pass_ = vk_must(context_->get_device().createRenderPass(info), "create showcase pass");
}

auto showcase_renderer::create_pipeline_() -> void {
    const std::array stages{vertex_shader_.get_stage_info(), fragment_shader_.get_stage_info()};

    const vk::PipelineVertexInputStateCreateInfo vertex_input{};

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount  = 1;

    const std::array dynamic_states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};

    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.dynamicStateCount = static_cast<uint32>(dynamic_states.size());
    dynamic_state.pDynamicStates    = dynamic_states.data();

    vk::PipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.polygonMode = vk::PolygonMode::eFill;
    rasterizer.lineWidth   = 1.0f;
    rasterizer.cullMode    = vk::CullModeFlagBits::eNone;
    rasterizer.frontFace   = vk::FrontFace::eCounterClockwise;

    vk::PipelineMultisampleStateCreateInfo multisampling{};
    multisampling.rasterizationSamples = sample_count;

    vk::PipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;

    vk::PipelineColorBlendStateCreateInfo color_blending{};
    color_blending.attachmentCount = 1;
    color_blending.pAttachments    = &blend;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable  = vk::True;
    depth_stencil.depthWriteEnable = vk::True;
    depth_stencil.depthCompareOp   = vk::CompareOp::eLess;

    vk::GraphicsPipelineCreateInfo info{};
    info.stageCount          = static_cast<uint32>(stages.size());
    info.pStages             = stages.data();
    info.pVertexInputState   = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState      = &viewport_state;
    info.pRasterizationState = &rasterizer;
    info.pMultisampleState   = &multisampling;
    info.pColorBlendState    = &color_blending;
    info.pDepthStencilState  = &depth_stencil;
    info.pDynamicState       = &dynamic_state;
    info.layout              = layout_;
    info.renderPass          = pass_;
    info.subpass             = 0;

    pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, info), "create showcase pipeline"
    );
}

auto showcase_renderer::make_image_(
    vk::Format format,
    vk::ImageUsageFlags usage,
    vk::ImageAspectFlags aspect,
    vk::SampleCountFlagBits samples
) const -> target_image {
    const vk::Device device = context_->get_device();
    target_image made;

    vk::ImageCreateInfo image_info{};
    image_info.imageType     = vk::ImageType::e2D;
    image_info.extent        = vk::Extent3D{extent_.width, extent_.height, 1};
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = 1;
    image_info.format        = format;
    image_info.tiling        = vk::ImageTiling::eOptimal;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage         = usage;
    image_info.samples       = samples;
    image_info.sharingMode   = vk::SharingMode::eExclusive;

    made.image = vk_must(device.createImage(image_info), "create showcase image");

    const vk::MemoryRequirements needs = device.getImageMemoryRequirements(made.image);

    vk::MemoryAllocateInfo alloc_info{};
    alloc_info.allocationSize  = needs.size;
    alloc_info.memoryTypeIndex = memory_type_for(
        context_->get_physical_device(),
        needs.memoryTypeBits,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );

    made.memory = vk_must(device.allocateMemory(alloc_info), "allocate showcase image");
    vk_must(device.bindImageMemory(made.image, made.memory, 0), "bind showcase image");

    vk::ImageViewCreateInfo view_info{};
    view_info.image                       = made.image;
    view_info.viewType                    = vk::ImageViewType::e2D;
    view_info.format                      = format;
    view_info.subresourceRange.aspectMask = aspect;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.layerCount = 1;

    made.view = vk_must(device.createImageView(view_info), "create showcase image view");
    return made;
}

auto showcase_renderer::destroy_image_(
    target_image& image
) const -> void {
    const vk::Device device = context_->get_device();

    if (image.view) {
        device.destroyImageView(image.view);
    }
    if (image.image) {
        device.destroyImage(image.image);
    }
    if (image.memory) {
        device.freeMemory(image.memory);
    }
    image = target_image{};
}

auto showcase_renderer::create_target_() -> void {
    if (extent_.width == 0 || extent_.height == 0) {
        return;
    }
    color_ = make_image_(
        color_format,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
        vk::ImageAspectFlagBits::eColor,
        vk::SampleCountFlagBits::e1
    );
    samples_ = make_image_(
        color_format,
        vk::ImageUsageFlagBits::eColorAttachment,
        vk::ImageAspectFlagBits::eColor,
        sample_count
    );
    depth_ = make_image_(
        depth_format,
        vk::ImageUsageFlagBits::eDepthStencilAttachment,
        vk::ImageAspectFlagBits::eDepth,
        sample_count
    );

    const std::array views{samples_.view, depth_.view, color_.view};

    vk::FramebufferCreateInfo info{};
    info.renderPass      = pass_;
    info.attachmentCount = static_cast<uint32>(views.size());
    info.pAttachments    = views.data();
    info.width           = extent_.width;
    info.height          = extent_.height;
    info.layers          = 1;

    framebuffer_ =
        vk_must(context_->get_device().createFramebuffer(info), "create showcase framebuffer");
    target_written_ = false;
}

auto showcase_renderer::destroy_target_() -> void {
    if (framebuffer_) {
        context_->get_device().destroyFramebuffer(framebuffer_);
        framebuffer_ = nullptr;
    }
    destroy_image_(color_);
    destroy_image_(samples_);
    destroy_image_(depth_);
}

auto showcase_renderer::resize(
    vk::Extent2D extent
) -> void {
    destroy_target_();
    extent_ = extent;
    create_target_();
}

auto showcase_renderer::retire_(
    std::unique_ptr<buffer> old
) -> void {
    if (old) {
        retired_.push_back({.held = std::move(old), .frames_left = frames_until_unused});
    }
}

auto showcase_renderer::reserve_quads_(
    uint32 count
) -> void {
    if (quads_ && count <= quad_capacity_) {
        return;
    }
    quad_capacity_ = std::max({count, quad_capacity_ * 2, first_quad_capacity});
    retire_(std::move(quads_));
    quads_ = std::make_unique<buffer>(
        *context_,
        static_cast<vk::DeviceSize>(quad_capacity_) * sizeof(quad),
        vk::BufferUsageFlagBits::eStorageBuffer,
        host_memory
    );
    if (!stored_quads_.empty()) {
        quads_->copy_from(stored_quads_.data(), stored_quads_.size() * sizeof(quad));
    }
}

auto showcase_renderer::reserve_indices_(
    uint32 quads
) -> void {
    if (indices_ && quads <= index_quads_) {
        return;
    }
    index_quads_ = std::max({quads, index_quads_ * 2, first_quad_capacity});

    constexpr std::array<uint32, indices_per_quad> corners{0, 1, 2, 2, 3, 0};
    std::vector<uint32> pattern;
    pattern.reserve(static_cast<std::size_t>(index_quads_) * indices_per_quad);
    for (uint32 at = 0; at < index_quads_; ++at) {
        for (const uint32 corner : corners) {
            pattern.push_back((at * vertices_per_quad) + corner);
        }
    }

    retire_(std::move(indices_));
    indices_ = std::make_unique<buffer>(
        *context_,
        pattern.size() * sizeof(uint32),
        vk::BufferUsageFlagBits::eIndexBuffer,
        host_memory
    );
    indices_->copy_from(pattern.data(), pattern.size() * sizeof(uint32));
}

auto showcase_renderer::mesh_of_(
    const vw::content::model_resource& voxels
) -> stored_mesh {
    const uint64 key = mesh_key_of(voxels.identity());
    if (const auto known = meshes_.find(key); known != meshes_.end()) {
        return known->second;
    }

    const mesh made = greedy_mesh_generator::generate_mesh_data(
        meshing_, mesh_source{.voxels = voxels.read(), .materials = &catalog_->materials}
    );
    const stored_mesh placed{
        .first_quad = static_cast<uint32>(stored_quads_.size()),
        .quad_count = static_cast<uint32>(made.quads.size()),
    };
    if (placed.quad_count > 0) {
        const bool fits = quads_ && placed.first_quad + placed.quad_count <= quad_capacity_;
        stored_quads_.insert(stored_quads_.end(), made.quads.begin(), made.quads.end());
        if (fits) {
            quads_->copy_from(
                made.quads.data(),
                made.quads.size() * sizeof(quad),
                static_cast<vk::DeviceSize>(placed.first_quad) * sizeof(quad)
            );
        } else {
            reserve_quads_(static_cast<uint32>(stored_quads_.size()));
        }
        reserve_indices_(placed.quad_count);
    }
    meshes_.emplace(key, placed);
    return placed;
}

auto showcase_renderer::submit(
    const vw::content::model_resource& voxels,
    const mat4f& placement,
    const mat4f& facing,
    vec2f cell_low,
    vec2f cell_high
) -> void {
    if (!voxels) {
        return;
    }
    const stored_mesh shown = mesh_of_(voxels);
    if (shown.quad_count == 0) {
        return;
    }

    vk::DrawIndexedIndirectCommand command{};
    command.indexCount    = shown.quad_count * indices_per_quad;
    command.instanceCount = 1;
    command.firstIndex    = 0;
    command.vertexOffset  = static_cast<int32>(shown.first_quad * vertices_per_quad);
    command.firstInstance = static_cast<uint32>(pieces_.size());

    commands_.push_back(command);
    pieces_.push_back({
        .placement = placement,
        .facing    = facing,
        .cell      = {cell_low.x, cell_low.y, cell_high.x, cell_high.y},
    });
}

auto showcase_renderer::bind_frame_(
    frame_data& held
) -> void {
    const vk::Device device = context_->get_device();

    if (!held.set) {
        vk::DescriptorSetAllocateInfo set_info{};
        set_info.descriptorPool     = pool_;
        set_info.descriptorSetCount = 1;
        set_info.pSetLayouts        = &set_layout_;

        held.set =
            vk_must(device.allocateDescriptorSets(set_info), "allocate showcase set").front();
        held.bound_quads  = nullptr;
        held.bound_pieces = nullptr;
    }
    if (held.bound_quads == quads_->get_buffer() &&
        held.bound_pieces == held.pieces->get_buffer()) {
        return;
    }

    const std::array<vk::DescriptorBufferInfo, 4> infos{
        vk::DescriptorBufferInfo{
            .buffer = quads_->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
        vk::DescriptorBufferInfo{
            .buffer = held.pieces->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
        vk::DescriptorBufferInfo{
            .buffer = palette_->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
        vk::DescriptorBufferInfo{
            .buffer = materials_->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
    };
    std::array<vk::WriteDescriptorSet, 4> writes{};
    for (uint32 index = 0; index < writes.size(); ++index) {
        writes[index].dstSet          = held.set;
        writes[index].dstBinding      = index;
        writes[index].descriptorCount = 1;
        writes[index].descriptorType  = vk::DescriptorType::eStorageBuffer;
        writes[index].pBufferInfo     = &infos[index];
    }
    device.updateDescriptorSets(writes, nullptr);

    held.bound_quads  = quads_->get_buffer();
    held.bound_pieces = held.pieces->get_buffer();
}

auto showcase_renderer::record(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    for (auto& old : retired_) {
        --old.frames_left;
    }
    std::erase_if(retired_, [](const retired_buffer& old) { return old.frames_left == 0; });

    if (!framebuffer_ || (pieces_.empty() && target_written_)) {
        return;
    }

    frame_data& held = frames_[frame];
    if (!pieces_.empty()) {
        const vk::DeviceSize piece_bytes = pieces_.size() * sizeof(showcase_piece_data);
        const vk::DeviceSize command_bytes =
            commands_.size() * sizeof(vk::DrawIndexedIndirectCommand);
        if (!held.pieces || held.pieces->get_size() < piece_bytes) {
            const auto count = std::max<vk::DeviceSize>(pieces_.size() * 2, first_piece_capacity);
            held.pieces      = std::make_unique<buffer>(
                *context_,
                count * sizeof(showcase_piece_data),
                vk::BufferUsageFlagBits::eStorageBuffer,
                host_memory
            );
            held.commands = std::make_unique<buffer>(
                *context_,
                count * sizeof(vk::DrawIndexedIndirectCommand),
                vk::BufferUsageFlagBits::eIndirectBuffer,
                host_memory
            );
        }
        held.pieces->copy_from(pieces_.data(), piece_bytes);
        held.commands->copy_from(commands_.data(), command_bytes);
        bind_frame_(held);
    }

    const std::array<vk::ClearValue, 3> clears{
        vk::ClearValue{.color = vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 0.0f}}},
        vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{1.0f, 0}},
        vk::ClearValue{.color = vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 0.0f}}},
    };

    vk::RenderPassBeginInfo pass_info{};
    pass_info.renderPass        = pass_;
    pass_info.framebuffer       = framebuffer_;
    pass_info.renderArea.offset = vk::Offset2D{0, 0};
    pass_info.renderArea.extent = extent_;
    pass_info.clearValueCount   = static_cast<uint32>(clears.size());
    pass_info.pClearValues      = clears.data();

    cmd.beginRenderPass(pass_info, vk::SubpassContents::eInline);
    if (!pieces_.empty()) {
        vk::Viewport viewport{};
        viewport.width    = static_cast<float32>(extent_.width);
        viewport.height   = static_cast<float32>(extent_.height);
        viewport.maxDepth = 1.0f;

        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline_);
        cmd.setViewport(0, viewport);
        cmd.setScissor(0, vk::Rect2D{{0, 0}, extent_});
        cmd.pushConstants<showcase_push_constants>(
            layout_,
            vk::ShaderStageFlagBits::eVertex,
            0,
            showcase_push_constants{
                .inverse_extent =
                    {1.0f / static_cast<float32>(extent_.width),
                     1.0f / static_cast<float32>(extent_.height)}
            }
        );
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout_, 0, held.set, nullptr);
        cmd.bindIndexBuffer(indices_->get_buffer(), 0, vk::IndexType::eUint32);
        cmd.drawIndexedIndirect(
            held.commands->get_buffer(),
            0,
            static_cast<uint32>(commands_.size()),
            sizeof(vk::DrawIndexedIndirectCommand)
        );
    }
    cmd.endRenderPass();
    target_written_ = true;
}

auto showcase_renderer::clear() -> void {
    pieces_.clear();
    commands_.clear();
}

auto showcase_renderer::get_stats() const -> showcase_stats {
    return {
        .pieces       = static_cast<uint32>(pieces_.size()),
        .meshes       = static_cast<uint32>(meshes_.size()),
        .stored_quads = static_cast<uint32>(stored_quads_.size()),
    };
}

}  // namespace vw::gfx
