export module vw.gfx:render.gbuffer;

import std;

import vw.core;
import :render.vulkan_context;
import :render.frame_graph;
import vulkan;

export namespace vw::gfx {

struct gbuffer_formats {
    static constexpr vk::Format albedo  = vk::Format::eR8G8B8A8Srgb;
    static constexpr vk::Format normal  = vk::Format::eA2B10G10R10UnormPack32;
    static constexpr vk::Format shading = vk::Format::eR8G8B8A8Unorm;
    static constexpr vk::Format motion  = vk::Format::eR16G16Sfloat;

    static constexpr uint32 color_count = 4;
};

struct render_target {
    vk::Image image         = nullptr;
    vk::DeviceMemory memory = nullptr;
    vk::ImageView view      = nullptr;
};

[[nodiscard]] auto make_render_target(
    vulkan_context& context,
    vk::Extent2D extent,
    vk::Format format,
    vk::ImageUsageFlags usage,
    vk::ImageAspectFlags aspect
) -> render_target;

auto destroy_render_target(vulkan_context& context, render_target& target) -> void;

struct packed_normal {
    uint32 x = 0;
    uint32 y = 0;
};

[[nodiscard]] auto pack_normal(vec3f normal) -> packed_normal;
[[nodiscard]] auto unpack_normal(packed_normal stored) -> vec3f;

class gbuffer final {
public:
    gbuffer(vulkan_context& context, vk::Extent2D extent);
    ~gbuffer();

    gbuffer(const gbuffer&)                    = delete;
    auto operator=(const gbuffer&) -> gbuffer& = delete;
    gbuffer(gbuffer&&)                         = delete;
    auto operator=(gbuffer&&) -> gbuffer&      = delete;

    auto resize(vk::Extent2D extent) -> void;

    [[nodiscard]] auto albedo() const -> const render_target& {
        return albedo_;
    }
    [[nodiscard]] auto normal() const -> const render_target& {
        return normal_;
    }
    [[nodiscard]] auto shading() const -> const render_target& {
        return shading_;
    }
    [[nodiscard]] auto motion() const -> const render_target& {
        return motion_;
    }
    [[nodiscard]] auto extent() const -> vk::Extent2D {
        return extent_;
    }

    [[nodiscard]] static auto targets(vk::Format depth) -> target_formats;

private:
    auto create_(vk::Extent2D extent) -> void;
    auto destroy_() -> void;

    vulkan_context* context_;
    render_target albedo_;
    render_target normal_;
    render_target shading_;
    render_target motion_;
    vk::Extent2D extent_{};
};

}  // namespace vw::gfx
