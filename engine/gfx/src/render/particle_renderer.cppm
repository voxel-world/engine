export module vw.gfx:render.particle_renderer;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :frames_in_flight;
import :resource;
import :render.vulkan_context;
import vulkan;

export namespace vw::gfx {

struct particle_instance {
    alignas(16) vec4f place;
    alignas(16) vec4f look;
};

static_assert(sizeof(particle_instance) == 32);

struct particle_draw_stats {
    uint32 instances = 0;
};

struct particle_pipeline_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout shadow;
    vk::DescriptorSetLayout lights;
    vk::DescriptorSetLayout palette;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout light_cache;
};

struct particle_bound_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet shadow;
    vk::DescriptorSet lights;
    vk::DescriptorSet palette;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet light_cache;
};

// см. docs/rendering.md#частицы
class particle_renderer {
public:
    particle_renderer(
        vulkan_context& context, vk::DescriptorPool descriptor_pool, vk::RenderPass render_pass,
        vk::SampleCountFlagBits samples, const particle_pipeline_layouts& layouts,
        const vk::PipelineShaderStageCreateInfo& fragment_stage
    );
    ~particle_renderer();

    particle_renderer(const particle_renderer&)                    = delete;
    auto operator=(const particle_renderer&) -> particle_renderer& = delete;
    particle_renderer(particle_renderer&&)                         = delete;
    auto operator=(particle_renderer&&) -> particle_renderer&      = delete;

    auto prepare(const ecs::particle_pool& pool, uint32 frame) -> void;
    auto draw(vk::CommandBuffer cmd, uint32 frame, const particle_bound_sets& sets) -> void;

    [[nodiscard]] auto get_stats() const -> const particle_draw_stats& {
        return stats_;
    }

private:
    struct frame_buffers {
        std::unique_ptr<storage_buffer> instances;
        uint32 capacity       = 0;
        vk::DescriptorSet set = nullptr;
    };

    auto create_pipeline_(
        vk::RenderPass render_pass, vk::SampleCountFlagBits samples,
        const particle_pipeline_layouts& layouts, const vk::PipelineShaderStageCreateInfo& fragment_stage
    ) -> void;
    auto ensure_capacity_(frame_buffers& buffers, uint32 instances) -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_ = nullptr;

    std::unique_ptr<shader> vertex_shader_;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout pipeline_layout_ = nullptr;
    vk::Pipeline pipeline_              = nullptr;

    std::array<frame_buffers, frames_in_flight> frames_{};
    std::vector<particle_instance> shown_;
    particle_draw_stats stats_;
    uint32 warming_frames_left_ = frames_in_flight + 1;
};

}  // namespace vw::gfx
