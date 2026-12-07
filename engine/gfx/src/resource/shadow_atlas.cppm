export module vw.gfx:resource.shadow_atlas;

import std;

import vw.core;
import vulkan;
import :frames_in_flight;
import :gpu_buffers;
import :resource.deletion_queue;
import :resource.light_source_pool;
import :resource.occupancy_clipmap;
import :resource.shader;
import :resource.shadow_tiles;

export namespace vw::gfx {

class vulkan_context;

struct shadow_trace_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout models;
};

struct shadow_trace_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet models;
};

class shadow_atlas {
public:
    static constexpr uint32 sampled_images = frames_in_flight;
    static constexpr uint32 storage_images = frames_in_flight;
    static constexpr uint32 first_records  = 1024;
    static constexpr uint32 first_jobs     = 256;
    static constexpr uint32 first_blocks   = 4096;

    shadow_atlas(
        vulkan_context& context,
        deletion_queue& deletion,
        vk::DescriptorPool descriptor_pool,
        const shadow_trace_layouts& layouts
    );
    ~shadow_atlas();

    shadow_atlas(const shadow_atlas&)                    = delete;
    auto operator=(const shadow_atlas&) -> shadow_atlas& = delete;
    shadow_atlas(shadow_atlas&&)                         = delete;
    auto operator=(shadow_atlas&&) -> shadow_atlas&      = delete;

    auto update(
        std::span<const gpu_light_source> records,
        vec3f eye,
        std::span<const packed_change> changes,
        std::span<const shadow_object> objects,
        uint32 frame
    ) -> void;

    auto record_trace(vk::CommandBuffer cmd, const shadow_trace_sets& sets, uint32 frame) -> void;

    [[nodiscard]] auto get_sampled_layout() const -> vk::DescriptorSetLayout {
        return sampled_layout_;
    }

    [[nodiscard]] auto get_sampled_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sampled_sets_[frame];
    }

    [[nodiscard]] auto get_settings() -> shadow_settings& {
        return settings_;
    }

    [[nodiscard]] auto get_stats() const -> const shadow_atlas_stats& {
        return planner_.get_stats();
    }

private:
    struct frame_buffers {
        std::unique_ptr<storage_buffer> tiles;
        std::unique_ptr<storage_buffer> jobs;
        std::unique_ptr<storage_buffer> blocks;
        uint32 tile_capacity  = 0;
        uint32 job_capacity   = 0;
        uint32 block_capacity = 0;
        uint32 block_count    = 0;
    };

    auto create_image_() -> void;
    auto create_layouts_() -> void;
    auto create_pipeline_(const shadow_trace_layouts& layouts) -> void;
    auto reserve_(uint32 frame, uint32 tiles, uint32 jobs, uint32 blocks) -> void;
    auto write_sets_(uint32 frame) -> void;
    auto gather_changes_(std::span<const packed_change> changes) -> void;

    vulkan_context* context_;
    deletion_queue* deletion_;
    vk::DescriptorPool descriptor_pool_ = nullptr;

    vk::Image image_               = nullptr;
    vk::DeviceMemory image_memory_ = nullptr;
    vk::ImageView view_            = nullptr;
    vk::Sampler sampler_           = nullptr;
    bool laid_out_                 = false;

    vk::DescriptorSetLayout trace_layout_   = nullptr;
    vk::DescriptorSetLayout sampled_layout_ = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> trace_sets_{};
    std::array<vk::DescriptorSet, frames_in_flight> sampled_sets_{};
    vk::PipelineLayout pipeline_layout_ = nullptr;
    vk::Pipeline pipeline_              = nullptr;
    std::unique_ptr<shader> shader_;

    std::array<frame_buffers, frames_in_flight> buffers_{};

    shadow_settings settings_;
    shadow_tile_planner planner_;
    std::vector<shadow_box> changed_;
    std::vector<gpu_shadow_job> jobs_;
    std::vector<gpu_shadow_block> blocks_;
};

}  // namespace vw::gfx
