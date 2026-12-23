module;

#include <cstddef>

export module vw.gfx:render.cull_pipeline;

import std;

import vw.core;
import :frames_in_flight;
import vw.world;
import :camera;
import :resource;
import :render.vulkan_context;
import :renderer.settings;
import :render.occluder_pass;
import vulkan;

namespace vw::gfx {
using namespace ::vw::ecs;
}

export namespace vw::gfx {

class vulkan_context;

inline constexpr uint32 cull_plane_count = 6;

struct cull_frustum_ubo {
    alignas(16) vec4f planes[cull_plane_count];

    alignas(16) vec4f eye;

    alignas(4) uint32 ring_count;
    alignas(4) float32 rings_per_doubling;
    alignas(4) uint32 hidden_region;

    alignas(16) vec4f rings;

    alignas(16) vec4f view_eye;
    alignas(16) vec4f view_forward;
    alignas(16) vec4f view_right;
    alignas(16) vec4f view_up;

    alignas(16) vec4<int32> occluder_levels[occluder_pyramid::most_levels];
    alignas(4) uint32 occluder_level_count;
    alignas(4) uint32 drawn_rings;
};

static_assert(offsetof(cull_frustum_ubo, planes) == 0);
static_assert(offsetof(cull_frustum_ubo, eye) == 96);
static_assert(offsetof(cull_frustum_ubo, ring_count) == 112);
static_assert(offsetof(cull_frustum_ubo, rings_per_doubling) == 116);
static_assert(offsetof(cull_frustum_ubo, hidden_region) == 120);
static_assert(offsetof(cull_frustum_ubo, rings) == 128);
static_assert(offsetof(cull_frustum_ubo, view_eye) == 144);
static_assert(offsetof(cull_frustum_ubo, view_forward) == 160);
static_assert(offsetof(cull_frustum_ubo, view_right) == 176);
static_assert(offsetof(cull_frustum_ubo, view_up) == 192);
static_assert(offsetof(cull_frustum_ubo, occluder_levels) == 208);
static_assert(offsetof(cull_frustum_ubo, occluder_level_count) == 400);
static_assert(offsetof(cull_frustum_ubo, drawn_rings) == 404);
static_assert(sizeof(cull_frustum_ubo) == 416);

struct cull_rings {
    vec3f origin{0.0F, 0.0F, 0.0F};
    float32 first_width = 1.0F;
    uint32 drawn        = combined_buffer::cull_ring_count;
};

struct cull_occlusion {
    occlusion_mode mode = occlusion_mode::off;
    vec3f eye{0.0F, 0.0F, 0.0F};
    vec3f forward{0.0F, 0.0F, 1.0F};
    vec3f right_over_span{1.0F, 0.0F, 0.0F};
    vec3f up_over_span{0.0F, 1.0F, 0.0F};
    float32 nearest_depth = 0.1F;
};

class cull_pipeline {
public:
    static constexpr float32 rings_per_doubling = 2.0F;

    [[nodiscard]] static auto rings_reaching(float32 farthest, float32 first_width) -> uint32;

    explicit cull_pipeline(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        vk::Buffer occluder_depths,
        vk::DeviceSize occluder_depths_bytes
    );
    ~cull_pipeline();

    cull_pipeline(const cull_pipeline&)                    = delete;
    auto operator=(const cull_pipeline&) -> cull_pipeline& = delete;
    cull_pipeline(cull_pipeline&&)                         = delete;
    auto operator=(cull_pipeline&&) -> cull_pipeline&      = delete;

    auto update_frustums(
        uint32 frame_index,
        const vw::spatial::frustum& view_frustum,
        const vec4f& eye,
        const cull_rings& rings,
        const cull_occlusion& occlusion
    ) -> void;

    auto dispatch(
        vk::CommandBuffer cmd,
        const std::vector<std::unique_ptr<combined_buffer>>& buffers,
        uint32 frame_index
    ) -> void;

    [[nodiscard]] auto get_buffer_descriptor_set_layout() const -> vk::DescriptorSetLayout {
        return buffer_descriptor_set_layout_;
    }

    [[nodiscard]] auto get_view_descriptor_set_layout() const -> vk::DescriptorSetLayout {
        return frustum_descriptor_set_layout_;
    }

    [[nodiscard]] auto get_view_descriptor_set(
        uint32 frame_index
    ) const -> vk::DescriptorSet {
        return frustum_descriptor_sets_[frame_index];
    }

private:
    auto create_descriptor_set_layouts_() -> void;
    auto create_pipeline_() -> void;
    auto create_frustum_ubos_(vk::Buffer occluder_depths, vk::DeviceSize occluder_depths_bytes)
        -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_ = nullptr;

    std::unique_ptr<shader> compute_shader_;
    vk::Pipeline compute_pipeline_                         = nullptr;
    vk::PipelineLayout compute_pipeline_layout_            = nullptr;
    vk::DescriptorSetLayout frustum_descriptor_set_layout_ = nullptr;
    vk::DescriptorSetLayout buffer_descriptor_set_layout_  = nullptr;

    std::array<std::unique_ptr<uniform_buffer>, frames_in_flight> frustum_ubos_;
    std::array<vk::DescriptorSet, frames_in_flight> frustum_descriptor_sets_{};
};

}  // namespace vw::gfx
