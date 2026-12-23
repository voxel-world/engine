export module vw.gfx:render.frame_graph;

import std;

import vw.core;
import vulkan;

export namespace vw::gfx {

struct access {
    vk::PipelineStageFlags2 stages{};
    vk::AccessFlags2 memory{};
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;

    [[nodiscard]] constexpr auto writes() const -> bool {
        constexpr vk::AccessFlags2 any_write = vk::AccessFlagBits2::eShaderWrite |
            vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eColorAttachmentWrite |
            vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
            vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eHostWrite |
            vk::AccessFlagBits2::eMemoryWrite;
        return static_cast<bool>(memory & any_write);
    }
};

namespace accesses {

inline constexpr access color_target{
    .stages = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
    .memory =
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
    .layout = vk::ImageLayout::eColorAttachmentOptimal,
};

inline constexpr access depth_target{
    .stages = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
        vk::PipelineStageFlagBits2::eLateFragmentTests,
    .memory = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
        vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
    .layout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
};

inline constexpr access fragment_sampled{
    .stages = vk::PipelineStageFlagBits2::eFragmentShader,
    .memory = vk::AccessFlagBits2::eShaderSampledRead,
    .layout = vk::ImageLayout::eShaderReadOnlyOptimal,
};

inline constexpr access compute_sampled{
    .stages = vk::PipelineStageFlagBits2::eComputeShader,
    .memory = vk::AccessFlagBits2::eShaderSampledRead,
    .layout = vk::ImageLayout::eShaderReadOnlyOptimal,
};

inline constexpr access compute_storage_read{
    .stages = vk::PipelineStageFlagBits2::eComputeShader,
    .memory = vk::AccessFlagBits2::eShaderStorageRead,
    .layout = vk::ImageLayout::eGeneral,
};

inline constexpr access compute_storage_write{
    .stages = vk::PipelineStageFlagBits2::eComputeShader,
    .memory = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
    .layout = vk::ImageLayout::eGeneral,
};

inline constexpr access transfer_read{
    .stages = vk::PipelineStageFlagBits2::eAllTransfer,
    .memory = vk::AccessFlagBits2::eTransferRead,
    .layout = vk::ImageLayout::eTransferSrcOptimal,
};

inline constexpr access transfer_write{
    .stages = vk::PipelineStageFlagBits2::eAllTransfer,
    .memory = vk::AccessFlagBits2::eTransferWrite,
    .layout = vk::ImageLayout::eTransferDstOptimal,
};

inline constexpr access present{
    .stages = vk::PipelineStageFlagBits2::eNone,
    .memory = vk::AccessFlagBits2::eNone,
    .layout = vk::ImageLayout::ePresentSrcKHR,
};

inline constexpr access acquired{
    .stages = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
    .memory = vk::AccessFlagBits2::eNone,
    .layout = vk::ImageLayout::eUndefined,
};

inline constexpr access geometry_read{
    .stages = vk::PipelineStageFlagBits2::eVertexInput | vk::PipelineStageFlagBits2::eVertexShader,
    .memory = vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead |
        vk::AccessFlagBits2::eShaderStorageRead,
};

inline constexpr access indirect_read{
    .stages = vk::PipelineStageFlagBits2::eDrawIndirect,
    .memory = vk::AccessFlagBits2::eIndirectCommandRead,
};

inline constexpr access compute_read{
    .stages = vk::PipelineStageFlagBits2::eComputeShader,
    .memory = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eUniformRead,
};

inline constexpr access compute_write{
    .stages = vk::PipelineStageFlagBits2::eComputeShader,
    .memory = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
};

inline constexpr access fragment_read{
    .stages = vk::PipelineStageFlagBits2::eFragmentShader,
    .memory = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eUniformRead,
};

inline constexpr access buffer_transfer_write{
    .stages = vk::PipelineStageFlagBits2::eAllTransfer,
    .memory = vk::AccessFlagBits2::eTransferWrite,
};

}  // namespace accesses

struct image_handle {
    uint32 index = std::numeric_limits<uint32>::max();

    friend constexpr auto operator==(image_handle, image_handle) -> bool = default;
};

struct buffer_handle {
    uint32 index = std::numeric_limits<uint32>::max();

    friend constexpr auto operator==(buffer_handle, buffer_handle) -> bool = default;
};

struct image_use {
    image_handle image;
    access how;
    bool discards = false;
};

struct buffer_use {
    buffer_handle buffer;
    access how;
};

struct frame_pass {
    std::string_view name;
    std::span<const image_use> images;
    std::span<const buffer_use> buffers;
};

struct frame_barriers {
    std::vector<vk::ImageMemoryBarrier2> images;
    vk::MemoryBarrier2 memory{};

    [[nodiscard]] auto has_memory() const -> bool {
        return static_cast<bool>(memory.srcStageMask) || static_cast<bool>(memory.dstStageMask);
    }

    [[nodiscard]] auto empty() const -> bool {
        return images.empty() && !has_memory();
    }
};

struct target_formats {
    static constexpr uint32 most_colors = 4;

    std::array<vk::Format, most_colors> colors{};
    uint32 color_count              = 0;
    vk::Format depth                = vk::Format::eUndefined;
    vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1;

    [[nodiscard]] auto rendering_info() const -> vk::PipelineRenderingCreateInfo {
        return vk::PipelineRenderingCreateInfo{
            .colorAttachmentCount    = color_count,
            .pColorAttachmentFormats = colors.data(),
            .depthAttachmentFormat   = depth,
        };
    }

    [[nodiscard]] static auto opaque_blends()
        -> std::array<vk::PipelineColorBlendAttachmentState, most_colors> {
        std::array<vk::PipelineColorBlendAttachmentState, most_colors> blends{};
        for (vk::PipelineColorBlendAttachmentState& blend : blends) {
            blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        }
        return blends;
    }
};

struct resource_state {
    vk::PipelineStageFlags2 written_by{};
    vk::AccessFlags2 written{};
    vk::PipelineStageFlags2 read_by{};
    vk::AccessFlags2 read{};
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
};

class frame_graph final {
public:
    auto add_image(vk::Image image, vk::ImageAspectFlags aspect) -> image_handle;
    auto rebind_image(image_handle handle, vk::Image image) -> void;
    auto add_buffer() -> buffer_handle;

    auto assume(image_handle handle, const access& state) -> void;
    auto forget(image_handle handle) -> void;

    [[nodiscard]] auto plan(const frame_pass& pass) -> const frame_barriers&;

    auto record(vk::CommandBuffer cmd, const frame_barriers& barriers) const -> void;

    template <typename Body>
    auto run(
        vk::CommandBuffer cmd, const frame_pass& pass, Body&& body
    ) -> void {
        record(cmd, plan(pass));
        begin_label(cmd, pass.name);
        std::forward<Body>(body)();
        end_label(cmd);
    }

    auto label_passes(bool on) -> void {
        labels_ = on;
    }
    auto begin_label(vk::CommandBuffer cmd, std::string_view name) const -> void;
    auto end_label(vk::CommandBuffer cmd) const -> void;

    [[nodiscard]] auto state_of(image_handle handle) const -> const resource_state&;
    [[nodiscard]] auto state_of(buffer_handle handle) const -> const resource_state&;

private:
    struct tracked_image {
        vk::Image image = nullptr;
        vk::ImageAspectFlags aspect{};
        resource_state state;
    };

    std::vector<tracked_image> images_;
    std::vector<resource_state> buffers_;
    frame_barriers barriers_;
    bool labels_ = false;
};

}  // namespace vw::gfx
