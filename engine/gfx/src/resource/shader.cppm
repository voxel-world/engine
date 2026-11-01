export module vw.gfx:resource.shader;

import std;

import vw.core;
import vulkan;

export namespace vw::gfx {
class vulkan_context;

enum class shader_type { VERTEX, FRAGMENT, COMPUTE };

class shader {
public:
    shader(vulkan_context& context, const std::string& path, shader_type type);
    ~shader();

    shader(const shader&)            = delete;
    shader& operator=(const shader&) = delete;

    shader(shader&&)            = delete;
    shader& operator=(shader&&) = delete;

    [[nodiscard]]
    auto get_stage_info() const -> vk::PipelineShaderStageCreateInfo;

    [[nodiscard]]
    auto get_module() const -> vk::ShaderModule {
        return shader_module_;
    }

private:
    [[nodiscard]]
    auto create_shader_module(std::span<const uint32> code) const -> vk::ShaderModule;


    vulkan_context* context_;

    vk::ShaderModule shader_module_;
    vk::ShaderStageFlagBits stage_;
};
}  // namespace vw::gfx
