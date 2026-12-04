module vw.gfx;

import std;
import vulkan;
import vw.core;
import :vk;
import :render.sprite_renderer;

namespace vw::gfx {

namespace {

constexpr uint32 most_sheets                = 64;
constexpr uint32 vertices_per_quad          = 6;
constexpr vk::Format sheet_format           = vk::Format::eR8G8B8A8Srgb;
constexpr uint32 frames_until_unused        = static_cast<uint32>(frames_in_flight) + 1;
constexpr vk::DeviceSize first_vertex_bytes = 4096 * 20;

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

    throw std::runtime_error("no memory type fits a sprite sheet");
}

auto whole_image() -> vk::ImageSubresourceRange {
    vk::ImageSubresourceRange range{};
    range.aspectMask = vk::ImageAspectFlagBits::eColor;
    range.levelCount = 1;
    range.layerCount = 1;
    return range;
}

}  // namespace

sprite_renderer::sprite_renderer(
    vulkan_context& context, const target_formats& composite_targets
)
    : context_(&context)
    , vertex_shader_(context, "shaders/sprite.vert.spv", shader_type::VERTEX)
    , fragment_shader_(context, "shaders/sprite.frag.spv", shader_type::FRAGMENT) {
    static_assert(sizeof(vertex) == 20);

    create_layouts_();
    pipeline_               = make_pipeline_(composite_targets, false);
    premultiplied_pipeline_ = make_pipeline_(composite_targets, true);
}

sprite_renderer::~sprite_renderer() {
    const vk::Device device = context_->get_device();

    for (auto& sheet : sheets_) {
        destroy_image_(sheet);
    }
    for (auto& old : retired_) {
        destroy_image_(old.image);
    }

    device.destroyPipeline(pipeline_);
    device.destroyPipeline(premultiplied_pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroyDescriptorPool(pool_);
    device.destroySampler(sampler_);
}

auto sprite_renderer::create_layouts_() -> void {
    const vk::Device device = context_->get_device();

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter     = vk::Filter::eNearest;
    sampler_info.minFilter     = vk::Filter::eNearest;
    sampler_info.mipmapMode    = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.maxAnisotropy = 1.0f;

    sampler_ = vk_must(device.createSampler(sampler_info), "create sprite sampler");

    const vk::DescriptorPoolSize pool_size{vk::DescriptorType::eCombinedImageSampler, most_sheets};

    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags         = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes    = &pool_size;
    pool_info.maxSets       = most_sheets;

    pool_ = vk_must(device.createDescriptorPool(pool_info), "create sprite descriptor pool");

    vk::DescriptorSetLayoutBinding sampled{};
    sampled.binding         = 0;
    sampled.descriptorType  = vk::DescriptorType::eCombinedImageSampler;
    sampled.descriptorCount = 1;
    sampled.stageFlags      = vk::ShaderStageFlagBits::eFragment;

    set_layout_ = vk_must(
        device.createDescriptorSetLayout({.bindingCount = 1, .pBindings = &sampled}),
        "create sprite set layout"
    );

    vk::PushConstantRange push{};
    push.offset     = 0;
    push.size       = sizeof(sprite_push_constants);
    push.stageFlags = vk::ShaderStageFlagBits::eVertex;

    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setLayoutCount         = 1;
    layout_info.pSetLayouts            = &set_layout_;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges    = &push;

    layout_ = vk_must(device.createPipelineLayout(layout_info), "create sprite pipeline layout");
}

auto sprite_renderer::make_pipeline_(
    const target_formats& composite_targets, bool premultiplied
) const -> vk::Pipeline {
    const std::array stages{vertex_shader_.get_stage_info(), fragment_shader_.get_stage_info()};

    vk::VertexInputBindingDescription binding{};
    binding.binding   = 0;
    binding.stride    = sizeof(vertex);
    binding.inputRate = vk::VertexInputRate::eVertex;

    const std::array attributes{
        vk::VertexInputAttributeDescription{
            .location = 0, .binding = 0, .format = vk::Format::eR32G32Sfloat, .offset = 0
        },
        vk::VertexInputAttributeDescription{
            .location = 1, .binding = 0, .format = vk::Format::eR32G32Sfloat, .offset = 8
        },
        vk::VertexInputAttributeDescription{
            .location = 2, .binding = 0, .format = vk::Format::eR32Uint, .offset = 16
        },
    };

    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.vertexBindingDescriptionCount   = 1;
    vertex_input.pVertexBindingDescriptions      = &binding;
    vertex_input.vertexAttributeDescriptionCount = static_cast<uint32>(attributes.size());
    vertex_input.pVertexAttributeDescriptions    = attributes.data();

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
    multisampling.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    blend.blendEnable         = vk::True;
    blend.srcColorBlendFactor = premultiplied ? vk::BlendFactor::eOne : vk::BlendFactor::eSrcAlpha;
    blend.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend.colorBlendOp        = vk::BlendOp::eAdd;
    blend.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    blend.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend.alphaBlendOp        = vk::BlendOp::eAdd;

    vk::PipelineColorBlendStateCreateInfo color_blending{};
    color_blending.attachmentCount = 1;
    color_blending.pAttachments    = &blend;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};

    vk::GraphicsPipelineCreateInfo info{};
    info.stageCount                                 = static_cast<uint32>(stages.size());
    info.pStages                                    = stages.data();
    info.pVertexInputState                          = &vertex_input;
    info.pInputAssemblyState                        = &input_assembly;
    info.pViewportState                             = &viewport_state;
    info.pRasterizationState                        = &rasterizer;
    info.pMultisampleState                          = &multisampling;
    info.pColorBlendState                           = &color_blending;
    info.pDepthStencilState                         = &depth_stencil;
    info.pDynamicState                              = &dynamic_state;
    info.layout                                     = layout_;
    const vk::PipelineRenderingCreateInfo rendering = composite_targets.rendering_info();
    info.pNext                                      = &rendering;

    return vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, info), "create sprite pipeline"
    );
}

auto sprite_renderer::make_image_(
    const image_rgba& pixels
) -> sheet_image {
    if (pixels.empty() || !pixels.is_consistent()) {
        throw std::runtime_error("a sprite sheet needs pixels that match its size");
    }

    const vk::Device device = context_->get_device();
    sheet_image made;
    made.extent = vk::Extent2D{pixels.width, pixels.height};

    vk::ImageCreateInfo image_info{};
    image_info.imageType     = vk::ImageType::e2D;
    image_info.extent        = vk::Extent3D{pixels.width, pixels.height, 1};
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = 1;
    image_info.format        = sheet_format;
    image_info.tiling        = vk::ImageTiling::eOptimal;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage   = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled;
    image_info.samples = vk::SampleCountFlagBits::e1;
    image_info.sharingMode = vk::SharingMode::eExclusive;

    made.image = vk_must(device.createImage(image_info), "create sprite sheet image");

    const vk::MemoryRequirements needs = device.getImageMemoryRequirements(made.image);

    vk::MemoryAllocateInfo alloc_info{};
    alloc_info.allocationSize  = needs.size;
    alloc_info.memoryTypeIndex = memory_type_for(
        context_->get_physical_device(),
        needs.memoryTypeBits,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );

    made.memory = vk_must(device.allocateMemory(alloc_info), "allocate sprite sheet image");
    vk_must(device.bindImageMemory(made.image, made.memory, 0), "bind sprite sheet image");

    vk::ImageViewCreateInfo view_info{};
    view_info.image            = made.image;
    view_info.viewType         = vk::ImageViewType::e2D;
    view_info.format           = sheet_format;
    view_info.subresourceRange = whole_image();

    made.view = vk_must(device.createImageView(view_info), "create sprite sheet view");
    made.set  = make_set_(made.view);

    made.staging = std::make_unique<buffer>(
        *context_,
        pixels.pixels.size(),
        vk::BufferUsageFlagBits::eTransferSrc,
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
    );
    made.staging->copy_from(pixels.pixels.data(), pixels.pixels.size());

    return made;
}

auto sprite_renderer::make_set_(
    vk::ImageView view
) const -> vk::DescriptorSet {
    const vk::Device device = context_->get_device();

    vk::DescriptorSetAllocateInfo set_info{};
    set_info.descriptorPool     = pool_;
    set_info.descriptorSetCount = 1;
    set_info.pSetLayouts        = &set_layout_;

    const vk::DescriptorSet made =
        vk_must(device.allocateDescriptorSets(set_info), "allocate sprite sheet set").front();

    vk::DescriptorImageInfo sampled{};
    sampled.sampler     = sampler_;
    sampled.imageView   = view;
    sampled.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

    vk::WriteDescriptorSet write{};
    write.dstSet          = made;
    write.dstBinding      = 0;
    write.descriptorCount = 1;
    write.descriptorType  = vk::DescriptorType::eCombinedImageSampler;
    write.pImageInfo      = &sampled;

    device.updateDescriptorSets(write, nullptr);
    return made;
}

auto sprite_renderer::add_view_sheet(
    vk::ImageView view
) -> sprite_sheet {
    sheet_image made;
    made.view     = view;
    made.set      = make_set_(view);
    made.uploaded = true;
    made.borrowed = true;
    sheets_.push_back(std::move(made));
    return {.index = static_cast<uint32>(sheets_.size() - 1)};
}

auto sprite_renderer::point_sheet(
    sprite_sheet sheet, vk::ImageView view
) -> void {
    if (sheet.index >= sheets_.size() || !sheets_[sheet.index].borrowed) {
        return;
    }
    sheet_image fresh;
    fresh.view     = view;
    fresh.set      = make_set_(view);
    fresh.uploaded = true;
    fresh.borrowed = true;
    retired_.push_back(
        {.image = std::move(sheets_[sheet.index]), .frames_left = frames_until_unused}
    );
    sheets_[sheet.index] = std::move(fresh);
}

auto sprite_renderer::destroy_image_(
    sheet_image& image
) const -> void {
    const vk::Device device = context_->get_device();

    if (image.set) {
        static_cast<void>(device.freeDescriptorSets(pool_, image.set));
    }
    if (image.view && !image.borrowed) {
        device.destroyImageView(image.view);
    }
    if (image.image) {
        device.destroyImage(image.image);
    }
    if (image.memory) {
        device.freeMemory(image.memory);
    }
    image = sheet_image{};
}

auto sprite_renderer::add_sheet(
    const image_rgba& pixels
) -> sprite_sheet {
    sheets_.push_back(make_image_(pixels));
    return {.index = static_cast<uint32>(sheets_.size() - 1)};
}

auto sprite_renderer::replace_sheet(
    sprite_sheet sheet, const image_rgba& pixels
) -> void {
    if (sheet.index >= sheets_.size()) {
        return;
    }
    sheet_image fresh = make_image_(pixels);
    retired_.push_back(
        {.image = std::move(sheets_[sheet.index]), .frames_left = frames_until_unused}
    );
    sheets_[sheet.index] = std::move(fresh);
}

auto sprite_renderer::submit(
    sprite_sheet sheet, std::span<const sprite_quad> quads
) -> void {
    if (sheet.index >= sheets_.size() || quads.empty()) {
        return;
    }

    const auto first = static_cast<uint32>(vertices_.size());
    for (const sprite_quad& quad : quads) {
        const uint32 tint = quad.tint.value;
        const vertex low_low{quad.low, quad.uv_low, tint};
        const vertex high_low{{quad.high.x, quad.low.y}, {quad.uv_high.x, quad.uv_low.y}, tint};
        const vertex high_high{quad.high, quad.uv_high, tint};
        const vertex low_high{{quad.low.x, quad.high.y}, {quad.uv_low.x, quad.uv_high.y}, tint};
        vertices_.insert(
            vertices_.end(), {low_low, high_low, high_high, high_high, low_high, low_low}
        );
    }
    const auto count = static_cast<uint32>(vertices_.size()) - first;

    if (!batches_.empty() && batches_.back().sheet == sheet.index) {
        batches_.back().count += count;
    } else {
        batches_.push_back({.sheet = sheet.index, .first = first, .count = count});
    }
}

auto sprite_renderer::record_uploads(
    vk::CommandBuffer cmd
) -> void {
    for (auto& old : retired_) {
        --old.frames_left;
        if (old.frames_left == 0) {
            destroy_image_(old.image);
        }
    }
    std::erase_if(retired_, [](const retired_image& old) { return old.frames_left == 0; });

    for (auto& sheet : sheets_) {
        if (sheet.uploaded || !sheet.staging) {
            continue;
        }

        vk::ImageMemoryBarrier to_write{};
        to_write.dstAccessMask       = vk::AccessFlagBits::eTransferWrite;
        to_write.oldLayout           = vk::ImageLayout::eUndefined;
        to_write.newLayout           = vk::ImageLayout::eTransferDstOptimal;
        to_write.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
        to_write.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
        to_write.image               = sheet.image;
        to_write.subresourceRange    = whole_image();

        cmd.pipelineBarrier(
            vk::PipelineStageFlagBits::eTopOfPipe,
            vk::PipelineStageFlagBits::eTransfer,
            {},
            nullptr,
            nullptr,
            to_write
        );

        vk::BufferImageCopy copy{};
        copy.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent                 = vk::Extent3D{sheet.extent.width, sheet.extent.height, 1};

        cmd.copyBufferToImage(
            sheet.staging->get_buffer(), sheet.image, vk::ImageLayout::eTransferDstOptimal, copy
        );

        vk::ImageMemoryBarrier to_read{};
        to_read.srcAccessMask       = vk::AccessFlagBits::eTransferWrite;
        to_read.dstAccessMask       = vk::AccessFlagBits::eShaderRead;
        to_read.oldLayout           = vk::ImageLayout::eTransferDstOptimal;
        to_read.newLayout           = vk::ImageLayout::eShaderReadOnlyOptimal;
        to_read.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
        to_read.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
        to_read.image               = sheet.image;
        to_read.subresourceRange    = whole_image();

        cmd.pipelineBarrier(
            vk::PipelineStageFlagBits::eTransfer,
            vk::PipelineStageFlagBits::eFragmentShader,
            {},
            nullptr,
            nullptr,
            to_read
        );

        sheet.uploaded = true;

        sheet_image spent;
        spent.staging = std::move(sheet.staging);
        retired_.push_back({.image = std::move(spent), .frames_left = frames_until_unused});
    }
}

auto sprite_renderer::draw(
    vk::CommandBuffer cmd, uint32 frame, vk::Extent2D extent
) -> void {
    if (batches_.empty() || extent.width == 0 || extent.height == 0) {
        return;
    }

    auto& held                  = frame_vertices_[frame];
    const vk::DeviceSize needed = vertices_.size() * sizeof(vertex);
    if (!held || held->get_size() < needed) {
        const vk::DeviceSize had = held ? held->get_size() : first_vertex_bytes;
        held = std::make_unique<vertex_buffer>(*context_, std::max(needed, had * 2));
    }
    held->copy_from_vector(vertices_);

    vk::Viewport viewport{};
    viewport.width    = static_cast<float32>(extent.width);
    viewport.height   = static_cast<float32>(extent.height);
    viewport.maxDepth = 1.0f;

    vk::Pipeline bound = pipeline_;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, bound);
    cmd.setViewport(0, viewport);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent});
    cmd.pushConstants<sprite_push_constants>(
        layout_,
        vk::ShaderStageFlagBits::eVertex,
        0,
        sprite_push_constants{
            .inverse_extent =
                {1.0f / static_cast<float32>(extent.width),
                 1.0f / static_cast<float32>(extent.height)}
        }
    );
    cmd.bindVertexBuffers(0, held->get_buffer(), vk::DeviceSize{0});

    for (const batch& now : batches_) {
        const sheet_image& sheet = sheets_[now.sheet];
        if (!sheet.uploaded) {
            continue;
        }
        const vk::Pipeline wanted = sheet.borrowed ? premultiplied_pipeline_ : pipeline_;
        if (wanted != bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, wanted);
            bound = wanted;
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout_, 0, sheet.set, nullptr);
        cmd.draw(now.count, 1, now.first, 0);
    }
}

auto sprite_renderer::clear() -> void {
    vertices_.clear();
    batches_.clear();
}

auto sprite_renderer::submitted_quads() const -> uint32 {
    return static_cast<uint32>(vertices_.size() / vertices_per_quad);
}

}  // namespace vw::gfx
