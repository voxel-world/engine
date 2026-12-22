module;

#include <cstddef>

export module vw.gfx:render.surface_light;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource;
import :render.vulkan_context;
import :render.gbuffer;
import :render.point_light_set;
import :render.surface_emitters;
import vulkan;

export namespace vw::gfx {

inline constexpr uint32 surface_cell_slots = 1U << 19U;
inline constexpr uint32 surface_cell_bytes = 100;

struct surface_light_push {
    alignas(16) vec4<uint32> extent;
    alignas(16) vec4f tune;
    alignas(16) vec4<uint32> rays;
    alignas(16) vec4f changed_low;
    alignas(16) vec4f changed_high;
};

static_assert(sizeof(surface_light_push) == 80);

struct surface_light_settings {
    float32 bounce       = 0.0F;
    float32 bounce_reach = 32.0F;
    float32 memory       = 12.0F;
    float32 strength     = 1.0F;
    float32 fill         = 0.35F;
    float32 world_fill   = 0.35F;
    float32 field_shadow = 0.3F;
    float32 exact_reach  = 150.0F;
};

struct surface_light_stats {
    uint32 cells    = 0;
    uint32 rays     = 0;
    uint32 refused  = 0;
    uint32 emitters = 0;
    uint32 dropped  = 0;
};

struct surface_light_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout models;
};

struct surface_light_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet models;
};

class surface_light final {
public:
    static constexpr vk::Format light_format = vk::Format::eR16G16Sfloat;
    static constexpr uint32 sampled_bindings = 2;

    surface_light(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        const surface_light_layouts& layouts,
        vk::Extent2D extent
    );
    ~surface_light();

    surface_light(const surface_light&)                    = delete;
    auto operator=(const surface_light&) -> surface_light& = delete;
    surface_light(surface_light&&)                         = delete;
    auto operator=(surface_light&&) -> surface_light&      = delete;

    auto resize(vk::Extent2D extent) -> void;
    auto bind_inputs(vk::ImageView depth, vk::ImageView normal) -> void;
    auto gather(
        ecs::world& world,
        const material_levels& emission,
        std::span<const point_light_record> carried,
        vec3f eye_voxels,
        uint32 frame_slot
    ) -> void;
    auto record(
        vk::CommandBuffer cmd,
        const surface_light_sets& sets,
        vec2<uint32> extent,
        uint32 frame_slot,
        bool denoised,
        uint32 ray_frame
    ) -> void;

    [[nodiscard]] auto light() const -> const render_target& {
        return light_;
    }

    [[nodiscard]] auto get_settings() -> surface_light_settings& {
        return settings_;
    }

    [[nodiscard]] auto get_stats() const -> const surface_light_stats& {
        return stats_;
    }

private:
    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    render_target light_{};
    std::array<std::unique_ptr<shader>, 4> shaders_;
    std::array<vk::Pipeline, 4> pipelines_{};
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};
    std::unique_ptr<device_storage_buffer> cells_;
    std::unique_ptr<device_storage_buffer> counters_;
    std::unique_ptr<device_storage_buffer> work_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> emitters_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> tiles_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> near_buffers_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> readback_;
    std::array<bool, frames_in_flight> written_{};

    surface_emitters gathered_;
    std::array<uint64, frames_in_flight> lit_sent_{};
    std::array<uint64, frames_in_flight> near_sent_{};
    uint32 frame_ = 0;
    bool cleared_ = false;
    surface_light_settings settings_;
    surface_light_stats stats_;
};

}  // namespace vw::gfx
