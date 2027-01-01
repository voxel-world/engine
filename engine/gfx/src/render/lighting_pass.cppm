module;

#include <cstddef>

export module vw.gfx:render.lighting_pass;

import std;

import vw.core;
import :resource;
import :render.vulkan_context;
import vulkan;

export namespace vw::gfx {

struct lighting_push {
    alignas(16) vec4f sky;
    alignas(16) vec4<uint32> extent;
    alignas(16) vec4f sun;
    alignas(16) vec4f moon;
    alignas(16) vec4f zenith;
    alignas(16) vec4f glow;
    alignas(16) vec4f band;
};

static_assert(offsetof(lighting_push, extent) == 16);
static_assert(offsetof(lighting_push, sun) == 32);
static_assert(offsetof(lighting_push, moon) == 48);
static_assert(offsetof(lighting_push, zenith) == 64);
static_assert(offsetof(lighting_push, glow) == 80);
static_assert(offsetof(lighting_push, band) == 96);
static_assert(sizeof(lighting_push) == 112);

struct lighting_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout light_map;
};

struct lighting_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet light_map;
};

struct lighting_inputs {
    vk::ImageView albedo;
    vk::ImageView normal;
    vk::ImageView shading;
    vk::ImageView motion;
    vk::ImageView depth;
    vk::ImageView lit;
    vk::ImageView rays;
    vk::ImageView surface;
};

class lighting_pass final {
public:
    static constexpr uint32 group_size     = 8;
    static constexpr uint32 sampled_inputs = 5;
    static constexpr uint32 storage_inputs = 1;
    static constexpr uint32 ray_inputs     = 2;

    lighting_pass(
        vulkan_context& context, vk::DescriptorPool descriptor_pool, const lighting_layouts& layouts
    );
    ~lighting_pass();

    lighting_pass(const lighting_pass&)                    = delete;
    auto operator=(const lighting_pass&) -> lighting_pass& = delete;
    lighting_pass(lighting_pass&&)                         = delete;
    auto operator=(lighting_pass&&) -> lighting_pass&      = delete;

    auto bind_inputs(const lighting_inputs& inputs) -> void;

    auto dispatch(vk::CommandBuffer cmd, const lighting_sets& sets, const lighting_push& push) const
        -> void;

private:
    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    shader compute_;
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline pipeline_              = nullptr;
    vk::DescriptorSet set_              = nullptr;
};

}  // namespace vw::gfx
