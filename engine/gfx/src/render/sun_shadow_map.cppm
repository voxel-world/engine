module;

#include <cstddef>

export module vw.gfx:render.sun_shadow_map;

import std;

import vw.core;
import :frames_in_flight;
import :gpu_buffers;
import :render.vulkan_context;
import :render.model_ray_set;
import vulkan;

export namespace vw::gfx {

inline constexpr uint32 sun_map_side     = 2048;
inline constexpr uint32 sun_map_cascades = 4;
inline constexpr uint32 sun_map_versions = 2;
inline constexpr uint32 sun_map_models   = sun_map_cascades * sun_map_versions;
inline constexpr uint32 sun_map_layers   = sun_map_models + 1;
inline constexpr std::array<float32, sun_map_cascades> sun_map_texels{0.0625F, 0.125F, 0.25F, 0.5F};
inline constexpr std::array<float32, sun_map_cascades> sun_map_model_texels{
    0.0625F, 0.0625F, 0.0625F, 0.0625F
};
inline constexpr float32 sun_map_move_texel = 0.25F;
inline constexpr uint32 sun_map_fade_frames = 8;
inline constexpr float32 sun_map_above      = 384.0F;
inline constexpr float32 sun_map_below      = 512.0F;
inline constexpr float32 sun_map_far_move   = 0.25F;
inline constexpr float32 sun_map_near_move  = 0.03125F;
inline constexpr float32 sun_map_drift      = 3.5e-4F;
inline constexpr int32 sun_map_chunk        = 64;
inline constexpr int32 sun_map_reach        = 1024;
inline constexpr uint32 sun_map_group       = 8;

struct sun_map_settings {
    bool enabled     = true;
    uint32 frames    = 16;
    float32 search   = 2.0F;
    float32 sharpest = 0.5F;
};

struct gpu_sun_map_version {
    vec4f toward{};
    vec4f across{};
    vec4f up{};
    vec4<int32> anchor{};
    std::array<vec4f, sun_map_cascades> cascades{};
};

static_assert(sizeof(gpu_sun_map_version) == 128);

struct gpu_sun_map_params {
    gpu_sun_map_version shown;
    gpu_sun_map_version previous;
    gpu_sun_map_version building;
    gpu_sun_map_version models;
    vec4f filter{};
};

static_assert(offsetof(gpu_sun_map_params, previous) == 128);
static_assert(offsetof(gpu_sun_map_params, building) == 256);
static_assert(offsetof(gpu_sun_map_params, models) == 384);
static_assert(offsetof(gpu_sun_map_params, filter) == 512);

struct sun_map_job {
    vec4<uint32> job{};
    vec4<int32> rect{};
};

namespace sun_map_jobs {

inline constexpr uint32 world  = 0;
inline constexpr uint32 models = 1;

}  // namespace sun_map_jobs

struct sun_map_rect {
    vec2i low{0, 0};
    vec2i high{0, 0};

    [[nodiscard]] auto empty() const -> bool {
        return high.x <= low.x || high.y <= low.y;
    }
    auto operator==(const sun_map_rect&) const -> bool = default;
};

struct sun_map_view {
    vec3i eye{};
    vec3i base{};
    vec3f toward{0.0F, 1.0F, 0.0F};
    bool fresh         = false;
    bool world_changed = false;
    uint32 tick        = 0;
    std::span<const model_ray_entry> models;
};

struct sun_map_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout models;
};

struct sun_map_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet models;
};

[[nodiscard]] auto sun_map_version_of(
    vec3f toward,
    vec3i anchor,
    uint32 first_layer,
    const std::array<float32, sun_map_cascades>& texels = sun_map_texels
) -> gpu_sun_map_version;
[[nodiscard]] auto sun_map_plane(const gpu_sun_map_version& version, vec3f at) -> vec3f;
[[nodiscard]] auto sun_map_models_rect(
    const gpu_sun_map_version& version, std::span<const model_ray_entry> models, vec3i base
) -> sun_map_rect;
[[nodiscard]] auto sun_map_union(sun_map_rect a, sun_map_rect b) -> sun_map_rect;
[[nodiscard]] auto sun_map_moved_far(const gpu_sun_map_version& version, vec3i eye) -> bool;
[[nodiscard]] auto sun_map_moved(const gpu_sun_map_version& version, vec3i eye, float32 share)
    -> bool;
[[nodiscard]] auto sun_map_drifted(const gpu_sun_map_version& version, vec3f toward) -> bool;
[[nodiscard]] auto sun_map_reaches(vec3i eye, vec3i chunk, bool whole_column) -> bool;

class sun_map_schedule final {
public:
    struct step {
        uint32 first_row = 0;
        uint32 rows      = 0;
        bool swaps       = false;
        bool starts      = false;
        uint32 slot      = 0;
    };

    auto plan(bool fresh, bool wanted, uint32 frames) -> step;
    auto forget() -> void;

    [[nodiscard]] auto shown_slot() const -> uint32 {
        return shown_;
    }
    [[nodiscard]] auto has_shown() const -> bool {
        return has_shown_;
    }
    [[nodiscard]] auto building() const -> bool {
        return next_ > 0;
    }
    [[nodiscard]] auto fade_share() const -> float32 {
        return static_cast<float32>(fade_) / static_cast<float32>(sun_map_fade_frames + 1);
    }

private:
    uint32 shown_   = 0;
    uint32 next_    = 0;
    uint32 fade_    = 0;
    bool has_shown_ = false;
};

class sun_shadow_map final {
public:
    static constexpr vk::Format format = vk::Format::eR32Sfloat;

    sun_shadow_map(
        vulkan_context& context, vk::DescriptorPool descriptor_pool, const sun_map_layouts& layouts
    );
    ~sun_shadow_map();

    sun_shadow_map(const sun_shadow_map&)                    = delete;
    auto operator=(const sun_shadow_map&) -> sun_shadow_map& = delete;
    sun_shadow_map(sun_shadow_map&&)                         = delete;
    auto operator=(sun_shadow_map&&) -> sun_shadow_map&      = delete;

    auto plan(
        const sun_map_view& view, const sun_map_settings& settings, float32 spread, uint32 frame
    ) -> void;
    auto record(vk::CommandBuffer cmd, const sun_map_sets& sets, uint32 frame) -> void;
    auto forget() -> void;

    [[nodiscard]] auto get_layout() const -> vk::DescriptorSetLayout {
        return set_layout_;
    }
    [[nodiscard]] auto get_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sets_[frame];
    }
    [[nodiscard]] auto ready() const -> bool {
        return schedule_.has_shown();
    }

private:
    auto create_image_() -> void;
    auto create_sets_() -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    shader build_shader_;
    vk::Image image_                    = nullptr;
    vk::DeviceMemory memory_            = nullptr;
    vk::ImageView view_                 = nullptr;
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline pipeline_              = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};
    std::array<std::unique_ptr<uniform_buffer>, frames_in_flight> params_;
    gpu_sun_map_params mirror_{};
    sun_map_schedule schedule_;
    std::vector<sun_map_job> jobs_;
    sun_map_rect models_written_{
        {0, 0}, {static_cast<int32>(sun_map_side), static_cast<int32>(sun_map_side)}
    };
    bool laid_out_ = false;
    bool stale_    = false;
};

}  // namespace vw::gfx
