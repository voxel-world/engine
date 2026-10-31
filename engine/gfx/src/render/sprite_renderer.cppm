export module vw.gfx:render.sprite_renderer;

import std;

import vw.core;
import :frames_in_flight;
import :resource;
import :render.vulkan_context;
import vulkan;

export namespace vw::gfx {

struct sprite_quad {
    vec2f low{0.0f, 0.0f};
    vec2f high{0.0f, 0.0f};
    vec2f uv_low{0.0f, 0.0f};
    vec2f uv_high{1.0f, 1.0f};
    color tint{255, 255, 255, 255};
};

struct sprite_push_constants {
    vec2f inverse_extent;
};

static_assert(sizeof(sprite_push_constants) == 8);

struct sprite_sheet {
    uint32 index = std::numeric_limits<uint32>::max();

    [[nodiscard]] auto is_valid() const -> bool {
        return index != std::numeric_limits<uint32>::max();
    }

    [[nodiscard]] auto operator==(const sprite_sheet&) const -> bool = default;
};

// см. docs/architecture/render-frame.md#кадр-и-вывод-изображения
class sprite_renderer {
public:
    sprite_renderer(vulkan_context& context, vk::RenderPass composite_pass);
    ~sprite_renderer();

    sprite_renderer(const sprite_renderer&)                    = delete;
    auto operator=(const sprite_renderer&) -> sprite_renderer& = delete;
    sprite_renderer(sprite_renderer&&)                         = delete;
    auto operator=(sprite_renderer&&) -> sprite_renderer&      = delete;

    [[nodiscard]] auto add_sheet(const image_rgba& pixels) -> sprite_sheet;
    auto replace_sheet(sprite_sheet sheet, const image_rgba& pixels) -> void;

    // см. docs/architecture/render-frame.md#кадр-и-вывод-изображения
    [[nodiscard]] auto add_view_sheet(vk::ImageView view) -> sprite_sheet;
    auto point_sheet(sprite_sheet sheet, vk::ImageView view) -> void;

    auto submit(sprite_sheet sheet, std::span<const sprite_quad> quads) -> void;

    auto record_uploads(vk::CommandBuffer cmd) -> void;
    auto draw(vk::CommandBuffer cmd, uint32 frame, vk::Extent2D extent) -> void;
    auto clear() -> void;

    [[nodiscard]] auto submitted_quads() const -> uint32;

private:
    struct vertex {
        vec2f pixel;
        vec2f uv;
        uint32 tint;
    };

    struct sheet_image {
        vk::Image image          = nullptr;
        vk::DeviceMemory memory  = nullptr;
        vk::ImageView view       = nullptr;
        vk::DescriptorSet set    = nullptr;
        std::unique_ptr<buffer> staging;
        vk::Extent2D extent{};
        bool uploaded = false;
        bool borrowed = false;
    };

    struct retired_image {
        sheet_image image;
        uint32 frames_left = 0;
    };

    struct batch {
        uint32 sheet = 0;
        uint32 first = 0;
        uint32 count = 0;
    };

    auto create_layouts_() -> void;
    [[nodiscard]] auto make_pipeline_(vk::RenderPass composite_pass, bool premultiplied) const
        -> vk::Pipeline;
    [[nodiscard]] auto make_image_(const image_rgba& pixels) -> sheet_image;
    [[nodiscard]] auto make_set_(vk::ImageView view) const -> vk::DescriptorSet;
    auto destroy_image_(sheet_image& image) const -> void;

    vulkan_context* context_;

    shader vertex_shader_;
    shader fragment_shader_;

    vk::Sampler sampler_               = nullptr;
    vk::DescriptorPool pool_           = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_         = nullptr;
    vk::Pipeline pipeline_             = nullptr;
    vk::Pipeline premultiplied_pipeline_ = nullptr;

    std::vector<sheet_image> sheets_;
    std::vector<retired_image> retired_;

    std::vector<vertex> vertices_;
    std::vector<batch> batches_;
    std::array<std::unique_ptr<vertex_buffer>, frames_in_flight> frame_vertices_;
};

}  // namespace vw::gfx
