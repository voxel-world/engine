export module vw.gfx:render.showcase_renderer;

import std;

import vw.core;
import vw.world.content;
import :frames_in_flight;
import :resource;
import :render.vulkan_context;
import vulkan;

export namespace vw::gfx {

struct showcase_push_constants {
    vec2f inverse_extent;
};

static_assert(sizeof(showcase_push_constants) == 8);

struct showcase_piece_data {
    mat4f placement;
    mat4f facing;
    vec4f cell;
};

static_assert(sizeof(showcase_piece_data) == 144);

struct showcase_stats {
    uint32 pieces       = 0;
    uint32 meshes       = 0;
    uint32 stored_quads = 0;
};

class showcase_renderer {
public:
    showcase_renderer(vulkan_context& context, const voxel_catalog& catalog, vk::Extent2D extent);
    ~showcase_renderer();

    showcase_renderer(const showcase_renderer&)                    = delete;
    auto operator=(const showcase_renderer&) -> showcase_renderer& = delete;
    showcase_renderer(showcase_renderer&&)                         = delete;
    auto operator=(showcase_renderer&&) -> showcase_renderer&      = delete;

    auto resize(vk::Extent2D extent) -> void;

    auto submit(
        vw::content::model voxels,
        const mat4f& placement,
        const mat4f& facing,
        vec2f cell_low,
        vec2f cell_high
    ) -> void;

    auto record(vk::CommandBuffer cmd, uint32 frame) -> void;
    auto clear() -> void;

    [[nodiscard]] auto get_view() const -> vk::ImageView {
        return color_.view;
    }

    [[nodiscard]] auto get_stats() const -> showcase_stats;

    [[nodiscard]] auto extent() const -> vk::Extent2D {
        return extent_;
    }

private:
    struct target_image {
        vk::Image image         = nullptr;
        vk::DeviceMemory memory = nullptr;
        vk::ImageView view      = nullptr;
    };

    struct stored_mesh {
        vw::content::model_revision revision = 0;
        uint32 first_quad                    = 0;
        uint32 quad_count                    = 0;
    };

    struct retired_buffer {
        std::unique_ptr<buffer> held;
        uint32 frames_left = 0;
    };

    struct frame_data {
        std::unique_ptr<buffer> pieces;
        std::unique_ptr<buffer> commands;
        vk::DescriptorSet set   = nullptr;
        vk::Buffer bound_quads  = nullptr;
        vk::Buffer bound_pieces = nullptr;
    };

    auto create_layouts_() -> void;
    auto create_pass_() -> void;
    auto create_pipeline_() -> void;
    auto create_target_() -> void;
    auto destroy_target_() -> void;
    auto fill_tables_(const voxel_catalog& catalog) -> void;
    [[nodiscard]] auto make_image_(
        vk::Format format,
        vk::ImageUsageFlags usage,
        vk::ImageAspectFlags aspect,
        vk::SampleCountFlagBits samples
    ) const -> target_image;
    auto destroy_image_(target_image& image) const -> void;
    [[nodiscard]] auto mesh_of_(vw::content::model voxels) -> stored_mesh;
    auto reserve_quads_(uint32 count) -> void;
    auto reserve_indices_(uint32 quads) -> void;
    auto retire_(std::unique_ptr<buffer> old) -> void;
    auto bind_frame_(frame_data& held) -> void;

    vulkan_context* context_;
    const voxel_catalog* catalog_;
    shader vertex_shader_;
    shader fragment_shader_;

    vk::Extent2D extent_{};
    target_image color_;
    target_image samples_;
    target_image depth_;
    vk::RenderPass pass_         = nullptr;
    vk::Framebuffer framebuffer_ = nullptr;
    bool target_written_         = false;

    vk::DescriptorPool pool_            = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline pipeline_              = nullptr;

    std::unique_ptr<buffer> palette_;
    std::unique_ptr<buffer> materials_;
    std::unique_ptr<buffer> quads_;
    std::unique_ptr<buffer> indices_;
    uint32 quad_capacity_ = 0;
    uint32 index_quads_   = 0;

    std::vector<quad> stored_quads_;
    std::unordered_map<vw::content::model_id, stored_mesh> meshes_;
    mesh_generation_storage meshing_;

    std::vector<showcase_piece_data> pieces_;
    std::vector<vk::DrawIndexedIndirectCommand> commands_;
    std::array<frame_data, frames_in_flight> frames_{};
    std::vector<retired_buffer> retired_;
};

}  // namespace vw::gfx
