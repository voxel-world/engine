export module vw.gfx:render.point_lights;

import std;

import vw.core;
import :frames_in_flight;
import :gpu_buffers;
import :resource;
import :render.vulkan_context;
import :render.gbuffer;
import :render.light_tiles;
import vulkan;

export namespace vw::gfx {

struct point_lights_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout tiles;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout models;
    vk::DescriptorSetLayout shadows;
};

struct point_lights_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet tiles;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet models;
    vk::DescriptorSet shadows;
};

[[nodiscard]] auto point_sampled_block(uint32 every) -> vec2<uint32>;
[[nodiscard]] auto point_sampled_at(vec2i pixel, uint32 frame, uint32 every) -> bool;

class point_lights final {
public:
    static constexpr uint32 group_size       = 8;
    static constexpr vk::Format light_format = vk::Format::eR16G16B16A16Sfloat;
    static constexpr uint32 sampled_bindings = 2;
    static constexpr uint32 storage_bindings = 3;
    static constexpr uint32 visibility_scale = 2;
    static constexpr vk::Format samples_format = vk::Format::eR16G16B16A16Sfloat;

    point_lights(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        const point_lights_layouts& layouts,
        vk::Extent2D extent
    );
    ~point_lights();

    point_lights(const point_lights&)                    = delete;
    auto operator=(const point_lights&) -> point_lights& = delete;
    point_lights(point_lights&&)                         = delete;
    auto operator=(point_lights&&) -> point_lights&      = delete;

    auto resize(vk::Extent2D extent) -> void;
    auto bind_inputs(vk::ImageView depth, vk::ImageView normal) -> void;
    auto record_trace(
        vk::CommandBuffer cmd, const point_lights_sets& sets, const light_tiles_push& push
    ) const -> void;
    auto record_resolve(
        vk::CommandBuffer cmd, const point_lights_sets& sets, const light_tiles_push& push
    ) const -> void;

    [[nodiscard]] auto light() const -> const render_target& {
        return light_;
    }

    [[nodiscard]] auto visibility() const -> const render_target& {
        return visibility_;
    }

    [[nodiscard]] auto samples() const -> const render_target& {
        return samples_;
    }

private:
    auto bind_(
        vk::CommandBuffer cmd,
        vk::Pipeline pipeline,
        const point_lights_sets& sets,
        const light_tiles_push& push
    ) const -> void;
    auto make_targets_() -> void;
    auto destroy_targets_() -> void;
    auto write_set_() -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    vk::Extent2D extent_;
    vk::ImageView depth_  = nullptr;
    vk::ImageView normal_ = nullptr;

    shader shader_;
    shader resolve_shader_;
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline pipeline_              = nullptr;
    vk::Pipeline resolve_pipeline_      = nullptr;
    vk::DescriptorSet set_              = nullptr;
    render_target light_{};
    render_target visibility_{};
    render_target samples_{};
};

}  // namespace vw::gfx
