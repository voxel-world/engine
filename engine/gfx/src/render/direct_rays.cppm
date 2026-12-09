module;

#include <cstddef>

export module vw.gfx:render.direct_rays;

import std;

import vw.core;
import :frames_in_flight;
import :gpu_buffers;
import :resource;
import :render.vulkan_context;
import :render.gbuffer;
import vulkan;

export namespace vw::gfx {

namespace direct_flags {

inline constexpr uint32 fresh   = 1U << 0U;
inline constexpr uint32 raw     = 1U << 1U;
inline constexpr uint32 spatial = 1U << 2U;

}  // namespace direct_flags

inline constexpr uint32 direct_history_frames = 16;
inline constexpr float32 direct_spatial_cells = 6.0F;
inline constexpr uint32 direct_spatial_taps   = 4;
inline constexpr float32 direct_bounce        = 0.25F;
inline constexpr uint32 direct_initial_draws  = 8;
inline constexpr uint32 direct_probe_stride   = 16;

struct gpu_light_reservoir {
    std::array<uint32, 4> light{};
    vec4f state{};
};

static_assert(offsetof(gpu_light_reservoir, light) == 0);
static_assert(offsetof(gpu_light_reservoir, state) == 16);
static_assert(sizeof(gpu_light_reservoir) == 32);

struct gpu_direct_probe {
    vec4f reference{};
    vec4f traced{};
};

static_assert(offsetof(gpu_direct_probe, traced) == 16);
static_assert(sizeof(gpu_direct_probe) == 32);

struct direct_verify_readback {
    vec2<uint32> probes{};
    std::vector<gpu_direct_probe> items;
};

struct direct_rays_push {
    alignas(16) vec4<uint32> extent;
    alignas(16) vec4f tune;
};

static_assert(offsetof(direct_rays_push, tune) == 16);
static_assert(sizeof(direct_rays_push) == 32);

[[nodiscard]] auto direct_cells_of(vec2<uint32> extent) -> vec2<uint32>;
[[nodiscard]] auto direct_probes_of(vec2<uint32> extent) -> vec2<uint32>;
[[nodiscard]] auto direct_rays_push_of(vec2<uint32> extent, uint32 frame, uint32 flags)
    -> direct_rays_push;

struct direct_rays_inputs {
    vk::ImageView depth;
    vk::ImageView normal;
    vk::ImageView motion;
};

struct direct_rays_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout lights;
    vk::DescriptorSetLayout emitters;
    vk::DescriptorSetLayout candidates;
    vk::DescriptorSetLayout models;
};

struct direct_rays_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet lights;
    vk::DescriptorSet emitters;
    vk::DescriptorSet candidates;
    vk::DescriptorSet models;
};

class direct_rays final {
public:
    static constexpr uint32 group_size       = 8;
    static constexpr uint32 history_count    = 2;
    static constexpr uint32 sampled_bindings = 8;
    static constexpr uint32 image_bindings   = 4;
    static constexpr uint32 buffer_bindings  = 4;

    static constexpr vk::Format raw_format     = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format history_format = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format depth_format   = vk::Format::eR16Sfloat;
    static constexpr vk::Format light_format   = vk::Format::eR16G16B16A16Sfloat;

    direct_rays(
        vulkan_context& context,
        deletion_queue& deletion,
        vk::DescriptorPool descriptor_pool,
        const direct_rays_layouts& layouts,
        vk::Extent2D extent
    );
    ~direct_rays();

    direct_rays(const direct_rays&)                    = delete;
    auto operator=(const direct_rays&) -> direct_rays& = delete;
    direct_rays(direct_rays&&)                         = delete;
    auto operator=(direct_rays&&) -> direct_rays&      = delete;

    auto resize(vk::Extent2D extent) -> void;
    auto bind_inputs(const direct_rays_inputs& inputs) -> void;
    auto advance() -> void;

    auto sample(
        vk::CommandBuffer cmd, const direct_rays_sets& sets, const direct_rays_push& push
    ) const -> void;
    auto shade(
        vk::CommandBuffer cmd, const direct_rays_sets& sets, const direct_rays_push& push
    ) const -> void;
    auto accumulate(
        vk::CommandBuffer cmd, const direct_rays_sets& sets, direct_rays_push push
    ) const -> void;
    auto settle(vk::CommandBuffer cmd, const direct_rays_sets& sets, direct_rays_push push) const
        -> void;
    auto verify(
        vk::CommandBuffer cmd,
        const direct_rays_sets& sets,
        const direct_rays_push& push,
        uint32 frame
    ) -> void;
    [[nodiscard]] auto take_verified(uint32 frame) -> std::optional<direct_verify_readback>;

    [[nodiscard]] auto extent() const -> vk::Extent2D {
        return extent_;
    }
    [[nodiscard]] auto raw() const -> const render_target& {
        return raw_;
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
        const direct_rays_sets& sets,
        const direct_rays_push& push,
        vec2<uint32> cover
    ) const -> void;
    auto order_buffers_(vk::CommandBuffer cmd) const -> void;

    vulkan_context* context_;
    deletion_queue* deletion_;
    vk::DescriptorPool descriptor_pool_;
    vk::Extent2D extent_;
    direct_rays_inputs inputs_{};
    shader sample_shader_;
    shader shade_shader_;
    shader denoise_shader_;
    shader reference_shader_;
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline sample_pipeline_       = nullptr;
    vk::Pipeline shade_pipeline_        = nullptr;
    vk::Pipeline denoise_pipeline_      = nullptr;
    vk::Pipeline reference_pipeline_    = nullptr;
    std::array<vk::DescriptorSet, history_count> sets_{};
    render_target raw_{};
    std::array<render_target, history_count> histories_{};
    std::array<render_target, history_count> history_depths_{};
    render_target light_{};
    std::array<std::unique_ptr<device_storage_buffer>, history_count> reservoirs_;
    std::unique_ptr<device_storage_buffer> temporal_;
    std::unique_ptr<device_storage_buffer> probes_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> probe_readback_;
    std::array<vec2<uint32>, frames_in_flight> probe_grid_{};
    uint32 written_ = 0;
};

}  // namespace vw::gfx
