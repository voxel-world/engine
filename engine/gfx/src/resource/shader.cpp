module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {
namespace {

auto to_vulkan_shader_stage(
    shader_type type
) -> vk::ShaderStageFlagBits {
    switch (type) {
        case shader_type::VERTEX:
            return vk::ShaderStageFlagBits::eVertex;
        case shader_type::FRAGMENT:
            return vk::ShaderStageFlagBits::eFragment;
        case shader_type::COMPUTE:
            return vk::ShaderStageFlagBits::eCompute;
    }
    throw std::runtime_error("unknown shader type");
}

}  // namespace

shader::shader(
    vulkan_context& context, const std::string& path, shader_type type
)
    : context_(&context) {
    stage_           = to_vulkan_shader_stage(type);
    const auto bytes = fs::read_bytes(path);
    if (!bytes) {
        throw std::runtime_error(fs::describe(bytes.error()));
    }
    if (bytes->empty() || bytes->size() % sizeof(uint32) != 0) {
        throw std::runtime_error(std::format("invalid SPIR-V size: {}", path));
    }
    std::vector<uint32> code(bytes->size() / sizeof(uint32));
    std::memcpy(code.data(), bytes->data(), bytes->size());
    shader_module_ = create_shader_module(code);
}

shader::~shader() {
    context_->get_device().destroyShaderModule(shader_module_);
}

auto shader::get_stage_info() const -> vk::PipelineShaderStageCreateInfo {
    return {
        .stage  = stage_,
        .module = shader_module_,
        .pName  = "main",
    };
}

auto shader::create_shader_module(
    std::span<const uint32> code
) const -> vk::ShaderModule {
    return vk_must(
        context_->get_device().createShaderModule({
            .codeSize = code.size_bytes(),
            .pCode    = code.data(),
        }),
        "create shader module"
    );
}

}  // namespace vw::gfx
