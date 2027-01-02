export module vw.gfx:render.particle_renderer;

import std;

import vw.core;
import vw.world;
import :presentation.particle;
import :frames_in_flight;
import :resource;
import :render.vulkan_context;
import :render.lit_pass;
import :render.frame_graph;
import vulkan;

export namespace vw::gfx {

struct particle_instance {
    alignas(16) vec4f place;
    alignas(16) vec4f look;
    alignas(16) vec4f previous;
};

static_assert(sizeof(particle_instance) == 48);

struct particle_draw_stats {
    uint32 instances = 0;
    uint32 cells     = 0;
};

class cell_instances {
public:
    auto track_edits(const ecs::world& world) -> void;
    auto update(
        const ecs::world& world,
        std::span<const ecs::entity> pending,
        std::span<const pending_cell_mesh> meshes = {},
        const occupancy_clipmap* occupancy        = nullptr
    ) -> void;
    [[nodiscard]] auto shown() const -> std::span<const particle_instance> {
        return shown_;
    }
    [[nodiscard]] auto centers() const -> std::span<const vec3f> {
        return centers_;
    }

private:
    struct track {
        vec2i key;
        vec3i to;
        voxel value;
        voxel_state state;
        vec3f previous;
        bool current = false;
    };
    const ecs::world_grid* grid_ = nullptr;
    uint64 seen_edit_            = 0;
    std::vector<vec3i> placed_;
    ecs::coord_map<vec2i, uint32> slots_;
    std::vector<track> tracks_;
    std::vector<particle_instance> shown_;
    std::vector<vec3f> centers_;
};

class particle_renderer {
public:
    particle_renderer(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        const target_formats& targets,
        const lit_pass_layouts& layouts,
        const vk::PipelineShaderStageCreateInfo& fragment_stage
    );
    ~particle_renderer();

    particle_renderer(const particle_renderer&)                    = delete;
    auto operator=(const particle_renderer&) -> particle_renderer& = delete;
    particle_renderer(particle_renderer&&)                         = delete;
    auto operator=(particle_renderer&&) -> particle_renderer&      = delete;

    auto prepare(
        const gfx::particle_pool& pool, std::span<const particle_instance> cells, uint32 frame
    ) -> void;
    auto draw(vk::CommandBuffer cmd, uint32 frame, const lit_pass_sets& sets) -> void;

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
        const target_formats& targets,
        const lit_pass_layouts& layouts,
        const vk::PipelineShaderStageCreateInfo& fragment_stage
    ) -> void;
    auto ensure_capacity_(frame_buffers& buffers, uint32 instances) -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_ = nullptr;

    std::unique_ptr<shader> vertex_shader_;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout pipeline_layout_ = nullptr;
    vk::Pipeline pipeline_              = nullptr;

    std::array<frame_buffers, frames_in_flight> frames_{};
    particle_draw_stats stats_;
    uint32 warming_frames_left_ = frames_in_flight + 1;
    std::vector<vec4f> shown_before_;
};

}  // namespace vw::gfx
