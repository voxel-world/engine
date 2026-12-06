module;

#include <cstddef>

export module vw.gfx:render.voxel_rays;

import std;

import vw.core;
import :resource;
import :render.vulkan_context;
import :render.gbuffer;
import vulkan;

export namespace vw::gfx {

struct ray_settings {
    bool sun_shadows        = true;
    bool ambient_rays       = true;
    bool source_rays        = true;
    bool show_raw           = false;
    float32 sun_disc_radius = 0.0175F;
    float32 sun_reach       = 384.0F;
    float32 ao_reach        = 6.0F;
    float32 ao_strength     = 1.0F;
    uint32 history_frames   = 32;
};

namespace ray_flags {

inline constexpr uint32 sun       = 1U << 0U;
inline constexpr uint32 ambient   = 1U << 1U;
inline constexpr uint32 raw       = 1U << 2U;
inline constexpr uint32 fresh     = 1U << 3U;
inline constexpr uint32 spatial   = 1U << 4U;
inline constexpr uint32 sun_idle  = 1U << 5U;
inline constexpr uint32 sun_fresh = 1U << 6U;
inline constexpr uint32 sources   = 1U << 7U;

}  // namespace ray_flags

inline constexpr float32 key_light_dark     = 1.0e-4F;
inline constexpr float32 key_light_jump_cos = 0.995F;
inline constexpr uint32 most_history_frames = 255;

struct voxel_rays_push {
    alignas(16) vec4<uint32> extent;
    alignas(16) vec4f light;
    alignas(16) vec4f reach;
};

static_assert(offsetof(voxel_rays_push, light) == 16);
static_assert(offsetof(voxel_rays_push, reach) == 32);
static_assert(sizeof(voxel_rays_push) == 48);

struct ray_frame {
    vec3f toward_light;
    bool key_light_lit = true;
    bool fresh         = false;
    bool sun_turned    = false;
    uint32 frame       = 0;
};

[[nodiscard]] auto key_light_jumped(const std::optional<vec3f>& traced, vec3f toward) -> bool;

[[nodiscard]] auto voxel_rays_flags(const ray_settings& settings, const ray_frame& frame) -> uint32;
[[nodiscard]] auto voxel_rays_push_of(
    const ray_settings& settings, const ray_frame& frame, vec2<uint32> extent
) -> voxel_rays_push;
[[nodiscard]] auto sun_pairs_of(vec2<uint32> extent) -> vec2<uint32>;
[[nodiscard]] auto sun_traced_side(int32 row, uint32 frame) -> uint32;
[[nodiscard]] auto ambient_extent_of(vec2<uint32> extent) -> vec2<uint32>;
[[nodiscard]] auto ambient_pixel_of(vec2i cell, uint32 frame, vec2<uint32> extent) -> vec2i;
[[nodiscard]] auto penumbra_spread(float32 disc_radius) -> float32;
[[nodiscard]] auto extent_of(vk::Extent2D extent) -> vec2<uint32>;

struct voxel_rays_inputs {
    vk::ImageView depth;
    vk::ImageView normal;
    vk::ImageView motion;
};

struct voxel_rays_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet lights;
};

class voxel_rays final {
public:
    static constexpr uint32 group_size       = 8;
    static constexpr uint32 history_count    = 2;
    static constexpr uint32 sampled_bindings = 12;
    static constexpr uint32 storage_bindings = 8;

    static constexpr vk::Format sun_format     = vk::Format::eR16G16Sfloat;
    static constexpr vk::Format ambient_format = vk::Format::eR16G16Sfloat;
    static constexpr vk::Format history_format = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format depth_format   = vk::Format::eR16Sfloat;
    static constexpr vk::Format light_format   = vk::Format::eR8G8B8A8Unorm;
    static constexpr vk::Format source_format  = vk::Format::eR16G16B16A16Sfloat;

    voxel_rays(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        vk::DescriptorSetLayout uniform_layout,
        vk::DescriptorSetLayout occupancy_layout,
        vk::DescriptorSetLayout light_layout,
        vk::Extent2D extent
    );
    ~voxel_rays();

    voxel_rays(const voxel_rays&)                    = delete;
    auto operator=(const voxel_rays&) -> voxel_rays& = delete;
    voxel_rays(voxel_rays&&)                         = delete;
    auto operator=(voxel_rays&&) -> voxel_rays&      = delete;

    auto resize(vk::Extent2D extent) -> void;
    auto bind_inputs(const voxel_rays_inputs& inputs) -> void;
    auto advance() -> void;

    auto trace_sun(
        vk::CommandBuffer cmd, const voxel_rays_sets& sets, const voxel_rays_push& push
    ) const -> void;
    auto trace_ambient(
        vk::CommandBuffer cmd, const voxel_rays_sets& sets, const voxel_rays_push& push
    ) const -> void;
    auto trace_sources(
        vk::CommandBuffer cmd, const voxel_rays_sets& sets, const voxel_rays_push& push
    ) const -> void;
    auto accumulate(vk::CommandBuffer cmd, const voxel_rays_sets& sets, voxel_rays_push push) const
        -> void;
    auto settle(vk::CommandBuffer cmd, const voxel_rays_sets& sets, voxel_rays_push push) const
        -> void;

    [[nodiscard]] auto traced_sun() const -> const render_target& {
        return traced_sun_;
    }
    [[nodiscard]] auto traced_ambient() const -> const render_target& {
        return traced_ambient_;
    }
    [[nodiscard]] auto history(
        uint32 slot
    ) const -> const render_target& {
        return histories_[slot];
    }
    [[nodiscard]] auto history_depth(
        uint32 slot
    ) const -> const render_target& {
        return history_depths_[slot];
    }
    [[nodiscard]] auto light() const -> const render_target& {
        return light_;
    }
    [[nodiscard]] auto traced_sources() const -> const render_target& {
        return traced_sources_;
    }
    [[nodiscard]] auto source_history(
        uint32 slot
    ) const -> const render_target& {
        return source_histories_[slot];
    }
    [[nodiscard]] auto source_light() const -> const render_target& {
        return source_light_;
    }
    [[nodiscard]] auto written_slot() const -> uint32 {
        return written_;
    }
    [[nodiscard]] auto read_slot() const -> uint32 {
        return (written_ + 1) % history_count;
    }

private:
    auto create_targets_() -> void;
    auto destroy_targets_() -> void;
    auto write_sets_() -> void;
    auto run_(
        vk::CommandBuffer cmd,
        vk::Pipeline pipeline,
        const voxel_rays_sets& sets,
        const voxel_rays_push& push,
        vk::Extent2D cover
    ) const -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    vk::Extent2D extent_;
    voxel_rays_inputs inputs_{};
    shader sun_shader_;
    shader ambient_shader_;
    shader denoise_shader_;
    shader source_shader_;
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline sun_pipeline_          = nullptr;
    vk::Pipeline ambient_pipeline_      = nullptr;
    vk::Pipeline denoise_pipeline_      = nullptr;
    vk::Pipeline source_pipeline_       = nullptr;
    std::array<vk::DescriptorSet, history_count> sets_{};
    render_target traced_sun_{};
    render_target traced_ambient_{};
    std::array<render_target, history_count> histories_{};
    std::array<render_target, history_count> history_depths_{};
    render_target light_{};
    render_target traced_sources_{};
    std::array<render_target, history_count> source_histories_{};
    render_target source_light_{};
    uint32 written_ = 0;
};

}  // namespace vw::gfx
