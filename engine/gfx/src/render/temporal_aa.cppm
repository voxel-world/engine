export module vw.gfx:render.temporal_aa;

import std;

import vw.core;
import :resource;
import :render.vulkan_context;
import :render.gbuffer;
import vulkan;

export namespace vw::gfx {

struct taa_settings {
    bool enabled           = true;
    float32 history_weight = 0.9F;
};

inline constexpr uint32 halton_phase_count = 8;

[[nodiscard]] auto halton(uint32 index, uint32 base) -> float32;
[[nodiscard]] auto halton_jitter(uint64 frame) -> vec2f;

struct taa_push {
    alignas(16) vec4<uint32> extent;
    alignas(16) vec4f params;
    alignas(16) vec4<uint32> source;
};

static_assert(sizeof(taa_push) == 48);

struct taa_inputs {
    vk::ImageView lit;
    vk::ImageView depth;
    vk::ImageView motion;
    vk::ImageView resolved;
};

class temporal_aa final {
public:
    static constexpr uint32 group_width        = 16;
    static constexpr uint32 group_height       = 8;
    static constexpr uint32 history_count      = 2;
    static constexpr uint32 sampled_inputs     = 4;
    static constexpr uint32 storage_outputs    = 2;
    static constexpr vk::Format history_format = vk::Format::eR16G16B16A16Sfloat;

    temporal_aa(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        vk::DescriptorSetLayout uniform_layout,
        vk::Extent2D extent,
        vk::Extent2D source
    );
    ~temporal_aa();

    temporal_aa(const temporal_aa&)                    = delete;
    auto operator=(const temporal_aa&) -> temporal_aa& = delete;
    temporal_aa(temporal_aa&&)                         = delete;
    auto operator=(temporal_aa&&) -> temporal_aa&      = delete;

    auto resize(vk::Extent2D extent, vk::Extent2D source) -> void;
    auto bind_inputs(const taa_inputs& inputs) -> void;
    auto advance() -> void;

    auto dispatch(
        vk::CommandBuffer cmd, vk::DescriptorSet uniform, const taa_settings& settings, bool fresh
    ) -> void;

    [[nodiscard]] auto history(
        uint32 slot
    ) const -> const render_target& {
        return histories_[slot];
    }
    [[nodiscard]] auto written_slot() const -> uint32 {
        return written_;
    }
    [[nodiscard]] auto read_slot() const -> uint32 {
        return (written_ + 1) % history_count;
    }

private:
    auto create_histories_() -> void;
    auto destroy_histories_() -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    vk::Extent2D extent_;
    vk::Extent2D source_;
    shader compute_;
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline pipeline_              = nullptr;
    std::array<vk::DescriptorSet, history_count> sets_{};
    std::array<render_target, history_count> histories_{};
    uint32 written_ = 0;
};

}  // namespace vw::gfx
