module;

#include <cstddef>

export module vw.gfx:render.light_tiles;

import std;

import vw.core;
import :frames_in_flight;
import :gpu_buffers;
import :resource;
import :render.vulkan_context;
import :render.gbuffer;
import vulkan;

export namespace vw::gfx {

inline constexpr uint32 light_tile_size       = 16;
inline constexpr uint32 light_tile_most_words = 8;
inline constexpr uint32 light_bucket_count    = 8;
inline constexpr uint32 light_most_traced     = 4;

namespace light_counter {

inline constexpr uint32 rays      = 0;
inline constexpr uint32 lit_tiles = 1;
inline constexpr uint32 most      = 2;
inline constexpr uint32 tiles     = 3;
inline constexpr uint32 buckets   = 4;
inline constexpr uint32 first_ray = buckets + light_bucket_count;
inline constexpr uint32 ray_stats = 10;
inline constexpr uint32 count     = first_ray + ray_stats;

}  // namespace light_counter

struct light_tiles_push {
    alignas(16) vec4<uint32> extent;
    alignas(16) vec4<uint32> lights;
    alignas(16) vec4f tune;
    alignas(16) vec4<uint32> shadow;
};

static_assert(offsetof(light_tiles_push, lights) == 16);
static_assert(offsetof(light_tiles_push, tune) == 32);
static_assert(offsetof(light_tiles_push, shadow) == 48);
static_assert(sizeof(light_tiles_push) == 64);

struct light_tile_stats {
    uint32 tiles     = 0;
    uint32 lit_tiles = 0;
    uint32 most      = 0;
    uint64 rays      = 0;
    std::array<uint32, light_bucket_count> buckets{};
    uint64 lit_rays      = 0;
    uint64 rock_rays     = 0;
    uint64 model_rays    = 0;
    uint64 steps         = 0;
    uint64 lit_steps     = 0;
    uint64 model_nodes   = 0;
    uint64 model_tests   = 0;
    uint64 model_entries = 0;
    uint64 map_reads     = 0;
    uint64 map_wrong     = 0;
};

[[nodiscard]] auto light_tiles_of(vec2<uint32> extent) -> vec2<uint32>;
[[nodiscard]] auto light_tiles_push_of(
    vec2<uint32> extent,
    uint32 words,
    uint32 lights,
    uint32 max_rays,
    uint32 scale,
    float32 min_contribution
) -> light_tiles_push;
[[nodiscard]] auto light_bucket_of(uint32 count) -> uint32;
[[nodiscard]] auto light_bucket_floor(uint32 bucket) -> uint32;
[[nodiscard]] auto light_tile_touches(vec3f low, vec3f high, vec3f centre, float32 radius) -> bool;

class light_tiles final {
public:
    static constexpr uint32 data_bindings = 3;

    light_tiles(
        vulkan_context& context,
        deletion_queue& deletion,
        vk::DescriptorPool descriptor_pool,
        vk::DescriptorSetLayout uniform,
        vk::Extent2D extent
    );
    ~light_tiles();

    light_tiles(const light_tiles&)                    = delete;
    auto operator=(const light_tiles&) -> light_tiles& = delete;
    light_tiles(light_tiles&&)                         = delete;
    auto operator=(light_tiles&&) -> light_tiles&      = delete;

    auto resize(vk::Extent2D extent) -> void;
    auto bind_inputs(vk::ImageView depth) -> void;
    auto bind_lights(vk::Buffer lights) -> void;

    auto clear_counters(vk::CommandBuffer cmd) const -> void;
    auto record(
        vk::CommandBuffer cmd, vk::DescriptorSet uniform, const light_tiles_push& push
    ) const -> void;
    auto record_readback(vk::CommandBuffer cmd, uint32 frame) -> void;
    auto collect_stats(uint32 frame) -> void;
    auto mark_idle() -> void;

    [[nodiscard]] auto get_data_layout() const -> vk::DescriptorSetLayout {
        return data_layout_;
    }

    [[nodiscard]] auto get_data_set() const -> vk::DescriptorSet {
        return data_set_;
    }

    [[nodiscard]] auto get_stats() const -> const light_tile_stats& {
        return stats_;
    }

    [[nodiscard]] auto mask_bytes() const -> vk::DeviceSize;

private:
    auto create_buffers_() -> void;
    auto destroy_buffers_() -> void;
    auto write_sets_() -> void;

    vulkan_context* context_;
    deletion_queue* deletion_;
    vk::DescriptorPool descriptor_pool_;
    vk::Extent2D extent_;
    vk::ImageView depth_ = nullptr;
    vk::Buffer lights_   = nullptr;

    shader shader_;
    vk::Sampler sampler_                  = nullptr;
    vk::DescriptorSetLayout input_layout_ = nullptr;
    vk::DescriptorSetLayout data_layout_  = nullptr;
    vk::PipelineLayout layout_            = nullptr;
    vk::Pipeline pipeline_                = nullptr;
    vk::DescriptorSet input_set_          = nullptr;
    vk::DescriptorSet data_set_           = nullptr;

    std::unique_ptr<device_storage_buffer> masks_;
    std::unique_ptr<device_storage_buffer> counters_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> readback_;
    std::array<bool, frames_in_flight> pending_{};
    light_tile_stats stats_;
};

}  // namespace vw::gfx
