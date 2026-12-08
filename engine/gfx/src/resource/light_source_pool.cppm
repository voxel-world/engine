module;

#include <cstddef>

export module vw.gfx:resource.light_source_pool;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource.mirrored_array;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

namespace light_source_kind {

inline constexpr uint32 cluster = 0;
inline constexpr uint32 point   = 1;

}  // namespace light_source_kind

struct gpu_light_source {
    alignas(16) vec3f low;
    uint32 kind = 0;
    alignas(16) vec3f high;
    float32 reach = 0.0F;
    alignas(16) vec3f centre;
    float32 power = 0.0F;
    alignas(16) vec3f radiance;
    uint32 voxels = 0;

    auto operator==(const gpu_light_source&) const -> bool = default;
};

static_assert(offsetof(gpu_light_source, low) == 0);
static_assert(offsetof(gpu_light_source, kind) == 12);
static_assert(offsetof(gpu_light_source, high) == 16);
static_assert(offsetof(gpu_light_source, reach) == 28);
static_assert(offsetof(gpu_light_source, centre) == 32);
static_assert(offsetof(gpu_light_source, power) == 44);
static_assert(offsetof(gpu_light_source, radiance) == 48);
static_assert(offsetof(gpu_light_source, voxels) == 60);
static_assert(sizeof(gpu_light_source) == 64);

[[nodiscard]] auto light_source_reach(const gpu_light_source& source) -> float32;
[[nodiscard]] auto light_source_centre(const gpu_light_source& source) -> vec3f;

struct light_source_stats {
    uint32 dynamic_lights = 0;
    uint32 uploaded       = 0;
};

class light_source_pool {
public:
    using world_type = ecs::world;

    static constexpr uint32 dynamic_capacity = 256;

    light_source_pool(
        vulkan_context& context,
        deletion_queue& deletion,
        vk::DescriptorPool descriptor_pool,
        vk::DescriptorSetLayout set_layout
    );
    ~light_source_pool();

    light_source_pool(const light_source_pool&)                    = delete;
    auto operator=(const light_source_pool&) -> light_source_pool& = delete;
    light_source_pool(light_source_pool&&)                         = delete;
    auto operator=(light_source_pool&&) -> light_source_pool&      = delete;

    auto update(world_type& world) -> void;
    auto record_uploads(vk::CommandBuffer cmd, uint32 frame) -> void;

    [[nodiscard]] auto get_descriptor_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sets_[frame];
    }

    [[nodiscard]] auto get_sets() const -> std::span<const vk::DescriptorSet> {
        return sets_;
    }

    [[nodiscard]] auto span() const -> uint32 {
        return used_;
    }

    [[nodiscard]] auto mirror() const -> std::span<const gpu_light_source> {
        return records_.mirror().first(used_);
    }

    [[nodiscard]] auto get_stats() const -> const light_source_stats& {
        return stats_;
    }

private:
    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_ = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};

    mirrored_array<gpu_light_source> records_;
    uint32 used_ = 0;

    light_source_stats stats_;
};

}  // namespace vw::gfx
