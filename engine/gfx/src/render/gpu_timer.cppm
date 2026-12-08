export module vw.gfx:render.gpu_timer;

import std;

import vw.core;
import :render.vulkan_context;
import vulkan;

export namespace vw::gfx {

enum class gpu_stage : uint32 {
    frame,
    buffer_upload,
    compute_cull,
    light_cull,
    world_pass,
    world_geometry,
    light_candidates,
    sun_rays,
    ao_rays,
    sun_map,
    sun_shade,
    ray_denoise,
    ray_settle,
    direct_rays,
    direct_denoise,
    light_tiles,
    light_shadows,
    point_lights,
    point_resolve,
    lighting,
    taa,
    overlay,
    world_imgui,
    bloom,
    composite,
    count,
};

inline constexpr uint32 gpu_stage_count = static_cast<uint32>(gpu_stage::count);

inline constexpr std::array<std::string_view, gpu_stage_count> gpu_stage_names{
    "gpu_frame",
    "gpu_buffer_upload",
    "gpu_compute_cull",
    "gpu_light_cull",
    "gpu_world_pass",
    "gpu_world_geometry",
    "gpu_light_candidates",
    "gpu_sun_rays",
    "gpu_ao_rays",
    "gpu_sun_map",
    "gpu_sun_shade",
    "gpu_ray_denoise",
    "gpu_ray_settle",
    "gpu_direct_rays",
    "gpu_direct_denoise",
    "gpu_light_tiles", "gpu_light_shadows",
    "gpu_point_lights",
    "gpu_point_resolve",
    "gpu_lighting",
    "gpu_taa",
    "gpu_overlay",
    "gpu_world_imgui",
    "gpu_bloom",
    "gpu_composite",
};

struct gpu_timing_stats {
    std::array<float32, gpu_stage_count> ms{};
    bool supported = false;
};

class gpu_timer final {
public:
    gpu_timer(vulkan_context& context, uint32 frame_count);
    ~gpu_timer();

    gpu_timer(const gpu_timer&)                    = delete;
    auto operator=(const gpu_timer&) -> gpu_timer& = delete;
    gpu_timer(gpu_timer&&)                         = delete;
    auto operator=(gpu_timer&&) -> gpu_timer&      = delete;

    auto reset(vk::CommandBuffer cmd, uint32 frame_index) -> void;
    auto begin(vk::CommandBuffer cmd, gpu_stage stage) const -> void;
    auto end(vk::CommandBuffer cmd, gpu_stage stage) const -> void;
    auto resolve(uint32 frame_index) -> void;

    [[nodiscard]] auto get_stats() const -> const gpu_timing_stats& {
        return stats_;
    }
    [[nodiscard]] auto is_supported() const -> bool {
        return supported_;
    }

private:
    [[nodiscard]] auto first_query_(uint32 frame_index) const -> uint32;

    vulkan_context* context_;
    vk::QueryPool pool_      = nullptr;
    uint32 frames_in_flight_ = 0;
    uint32 recording_frame_  = 0;
    float64 period_ns_       = 0.0;
    uint64 valid_mask_       = 0;
    bool supported_          = false;
    std::vector<uint8> frame_recorded_;
    std::vector<uint64> scratch_;
    gpu_timing_stats stats_{};
};

}  // namespace vw::gfx
