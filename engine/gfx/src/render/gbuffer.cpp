module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr float32 normal_zero  = 512.0F;
constexpr float32 normal_reach = 511.0F;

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

    throw std::runtime_error("no memory type fits a render target");
}

auto sign_of(
    float32 value
) -> float32 {
    return value >= 0.0F ? 1.0F : -1.0F;
}

}  // namespace

auto make_render_target(
    vulkan_context& context,
    vk::Extent2D extent,
    vk::Format format,
    vk::ImageUsageFlags usage,
    vk::ImageAspectFlags aspect
) -> render_target {
    const vk::Device device = context.get_device();
    render_target target;

    vk::ImageCreateInfo image_info{};
    image_info.imageType     = vk::ImageType::e2D;
    image_info.extent        = vk::Extent3D{extent.width, extent.height, 1};
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = 1;
    image_info.format        = format;
    image_info.tiling        = vk::ImageTiling::eOptimal;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage         = usage;
    image_info.samples       = vk::SampleCountFlagBits::e1;
    image_info.sharingMode   = vk::SharingMode::eExclusive;
    target.image = vk_must(device.createImage(image_info), "create render target image");

    const vk::MemoryRequirements needs = device.getImageMemoryRequirements(target.image);
    vk::MemoryAllocateInfo alloc_info{};
    alloc_info.allocationSize  = needs.size;
    alloc_info.memoryTypeIndex = memory_type_for(
        context.get_physical_device(),
        needs.memoryTypeBits,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );
    target.memory = vk_must(device.allocateMemory(alloc_info), "allocate render target memory");
    vk_must(device.bindImageMemory(target.image, target.memory, 0), "bind render target memory");

    vk::ImageViewCreateInfo view_info{};
    view_info.image            = target.image;
    view_info.viewType         = vk::ImageViewType::e2D;
    view_info.format           = format;
    view_info.subresourceRange = vk::ImageSubresourceRange{aspect, 0, 1, 0, 1};
    target.view = vk_must(device.createImageView(view_info), "create render target view");

    return target;
}

auto destroy_render_target(
    vulkan_context& context, render_target& target
) -> void {
    const vk::Device device = context.get_device();
    if (target.view != nullptr) {
        device.destroyImageView(target.view);
    }
    if (target.image != nullptr) {
        device.destroyImage(target.image);
    }
    if (target.memory != nullptr) {
        device.freeMemory(target.memory);
    }
    target = render_target{};
}

auto pack_normal(
    vec3f normal
) -> packed_normal {
    const float32 spread = std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z);
    float32 x            = normal.x / spread;
    float32 y            = normal.y / spread;
    if (normal.z < 0.0F) {
        const float32 folded_x = (1.0F - std::abs(y)) * sign_of(x);
        const float32 folded_y = (1.0F - std::abs(x)) * sign_of(y);
        x                      = folded_x;
        y                      = folded_y;
    }
    return packed_normal{
        .x = static_cast<uint32>(std::lround((x * normal_reach) + normal_zero)),
        .y = static_cast<uint32>(std::lround((y * normal_reach) + normal_zero)),
    };
}

auto unpack_normal(
    packed_normal stored
) -> vec3f {
    float32 x       = (static_cast<float32>(stored.x) - normal_zero) / normal_reach;
    float32 y       = (static_cast<float32>(stored.y) - normal_zero) / normal_reach;
    const float32 z = 1.0F - std::abs(x) - std::abs(y);
    const float32 t = std::clamp(-z, 0.0F, 1.0F);
    x += x >= 0.0F ? -t : t;
    y += y >= 0.0F ? -t : t;
    const float32 length = std::sqrt((x * x) + (y * y) + (z * z));
    return vec3f{x / length, y / length, z / length};
}

gbuffer::gbuffer(
    vulkan_context& context, vk::Extent2D extent
)
    : context_(&context) {
    create_(extent);
}

gbuffer::~gbuffer() {
    destroy_();
}

auto gbuffer::resize(
    vk::Extent2D extent
) -> void {
    destroy_();
    create_(extent);
}

auto gbuffer::targets(
    vk::Format depth
) -> target_formats {
    return target_formats{
        .colors =
            {gbuffer_formats::albedo,
             gbuffer_formats::normal,
             gbuffer_formats::shading,
             gbuffer_formats::motion},
        .color_count = gbuffer_formats::color_count,
        .depth       = depth,
    };
}

auto gbuffer::create_(
    vk::Extent2D extent
) -> void {
    constexpr vk::ImageUsageFlags usage =
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    constexpr vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;

    extent_  = extent;
    albedo_  = make_render_target(*context_, extent, gbuffer_formats::albedo, usage, aspect);
    normal_  = make_render_target(*context_, extent, gbuffer_formats::normal, usage, aspect);
    shading_ = make_render_target(*context_, extent, gbuffer_formats::shading, usage, aspect);
    motion_  = make_render_target(*context_, extent, gbuffer_formats::motion, usage, aspect);
}

auto gbuffer::destroy_() -> void {
    destroy_render_target(*context_, albedo_);
    destroy_render_target(*context_, normal_);
    destroy_render_target(*context_, shading_);
    destroy_render_target(*context_, motion_);
}

}  // namespace vw::gfx
