module;

#include <cstddef>

export module vw.gfx:render.grass;

import std;

import vw.core;
import :frames_in_flight;
import vw.world.content;
import vw.world;
import :camera;
import :resource;
import :render.vulkan_context;
import :render.lit_pass;
import :render.frame_graph;
import :renderer.settings;
import vulkan;

export namespace vw::gfx {

struct grass_instance {
    alignas(16) vec4f place;
    alignas(16) vec4f light;
};

static_assert(offsetof(grass_instance, light) == 16);
static_assert(sizeof(grass_instance) == 32);

struct grass_cull_chunk {
    alignas(16) vec4f low;
    alignas(16) vec4f high;
};

static_assert(offsetof(grass_cull_chunk, high) == 16);
static_assert(sizeof(grass_cull_chunk) == 32);

struct grass_push_constants {
    alignas(16) vec4f wind;
    alignas(16) vec4f eye;
    alignas(16) vec4f shape;
    alignas(16) vec4f previous_wind;
};

static_assert(offsetof(grass_push_constants, eye) == 16);
static_assert(offsetof(grass_push_constants, shape) == 32);
static_assert(offsetof(grass_push_constants, previous_wind) == 48);
static_assert(sizeof(grass_push_constants) == 64);

struct grass_stats {
    uint32 instances = 0;
    uint32 meshes    = 0;
    uint32 draws     = 0;
    uint32 chunks    = 0;
};

class grass_renderer {
public:
    grass_renderer(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        const target_formats& targets,
        const lit_pass_layouts& layouts,
        const vk::PipelineShaderStageCreateInfo& fragment_stage,
        vk::DescriptorSetLayout view_layout,
        model_occupancy_buffer& model_volumes,
        const voxel_catalog& catalog
    );
    ~grass_renderer();

    grass_renderer(const grass_renderer&)                    = delete;
    auto operator=(const grass_renderer&) -> grass_renderer& = delete;
    grass_renderer(grass_renderer&&)                         = delete;
    auto operator=(grass_renderer&&) -> grass_renderer&      = delete;

    auto prepare(
        ecs::world& world,
        const camera& camera,
        const grass_settings& settings,
        const wind_settings& wind,
        float32 wind_time,
        uint32 frame
    ) -> void;
    auto cull(vk::CommandBuffer cmd, uint32 frame, vk::DescriptorSet view) -> void;
    auto draw(vk::CommandBuffer cmd, uint32 frame, const lit_pass_sets& sets) -> void;

    [[nodiscard]] auto get_stats() const -> const grass_stats& {
        return stats_;
    }

private:
    struct tuft_mesh {
        uint32 quad_offset = 0;
        uint32 quad_count  = 0;
        instance_corners corners{};
    };

    struct chunk_grass {
        uint64 revision      = 0;
        uint64 look_revision = 0;
        std::vector<std::pair<uint16, grass_instance>> instances;
        vec3f lowest{0.0F, 0.0F, 0.0F};
        vec3f highest{0.0F, 0.0F, 0.0F};
        uint64 seen = 0;
    };

    struct visible_chunk {
        const chunk_grass* grass = nullptr;
        spatial::aabb bounds;
    };

    struct frame_buffers {
        std::unique_ptr<storage_buffer> chunks;
        std::unique_ptr<storage_buffer> command_chunks;
        std::unique_ptr<storage_buffer> staged_commands;
        std::unique_ptr<device_storage_buffer> commands;
        std::unique_ptr<storage_buffer> instances;
        std::unique_ptr<storage_buffer> quads;
        uint32 chunk_capacity      = 0;
        uint32 instance_capacity   = 0;
        uint32 quad_capacity       = 0;
        uint32 command_capacity    = 0;
        uint64 quads_written       = 0;
        vk::DescriptorSet set      = nullptr;
        vk::DescriptorSet cull_set = nullptr;
    };

    auto create_pipeline_(
        const target_formats& targets,
        const lit_pass_layouts& layouts,
        const vk::PipelineShaderStageCreateInfo& fragment_stage
    ) -> void;
    auto refresh_chunk_(
        const ecs::world_grid& grid, vec3i coord, const ecs::chunk& c, chunk_grass& entry
    ) -> bool;
    [[nodiscard]] auto mesh_for_(uint8 form, color_id look) -> std::optional<uint16>;
    auto create_cull_pipeline_(vk::DescriptorSetLayout view_layout) -> void;
    auto ensure_frame_buffers_(
        frame_buffers& buffers, uint32 chunks, uint32 instances, uint32 commands
    ) -> void;

    vulkan_context* context_;
    const voxel_catalog* catalog_;
    model_occupancy_buffer* model_volumes_;
    vk::DescriptorPool descriptor_pool_ = nullptr;

    std::unique_ptr<shader> vertex_shader_;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout pipeline_layout_ = nullptr;
    vk::Pipeline pipeline_              = nullptr;

    std::unique_ptr<shader> cull_shader_;
    vk::DescriptorSetLayout cull_set_layout_ = nullptr;
    vk::PipelineLayout cull_pipeline_layout_ = nullptr;
    vk::Pipeline cull_pipeline_              = nullptr;

    std::unique_ptr<index_buffer> indices_;

    std::vector<quad> quads_;
    std::vector<tuft_mesh> meshes_;
    std::unordered_map<uint16, uint16> mesh_by_kind_;
    uint64 quads_revision_ = 0;
    mesh_generation_storage mesh_scratch_;

    std::unordered_map<vec3i, chunk_grass> chunks_;
    std::vector<visible_chunk> visible_;
    std::vector<grass_cull_chunk> chunk_records_;
    std::vector<uint32> command_chunks_;
    uint64 frame_number_ = 0;
    std::vector<std::pair<uint16, grass_instance>> fresh_instances_;
    std::optional<budget_slice> tufts_;

    std::array<frame_buffers, frames_in_flight> frames_{};
    std::vector<vk::DrawIndexedIndirectCommand> commands_;
    grass_push_constants push_{};
    bool winded_ = false;

    grass_stats stats_;
};

}  // namespace vw::gfx
