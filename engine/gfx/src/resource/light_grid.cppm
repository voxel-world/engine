export module vw.gfx:resource.light_grid;

import std;

import vw.core;
import :resource.clusters;
import :frames_in_flight;
import vw.world;
import :camera;
import :gpu_buffers;
import :resource.light_buffer;
import vulkan;

namespace vw::gfx {
using namespace ::vw::ecs;
}

export namespace vw::gfx {

enum class cluster_readback_level : uint8 {
    off,
    counts,
    full,
};

struct cluster_readback {
    gfx::cluster_grid grid{};
    uint32 cap = 0;

    std::vector<gfx::view_capsule> columns;

    std::vector<uint32> cluster_counts;
    uint32 overflow_count = 0;

    std::vector<uint32> indices;
};

class light_grid {
public:
    light_grid(
        vulkan_context& context,
        deletion_queue& deletion,
        vk::DescriptorPool descriptor_pool,
        vk::DescriptorSetLayout light_set_layout,
        std::span<const vk::DescriptorSet> light_sets
    );
    ~light_grid();

    light_grid(const light_grid&)                    = delete;
    auto operator=(const light_grid&) -> light_grid& = delete;
    light_grid(light_grid&&)                         = delete;
    auto operator=(light_grid&&) -> light_grid&      = delete;

    auto set_grid(const gfx::cluster_grid& grid, uint32 cap) -> void;

    auto dispatch(
        vk::CommandBuffer cmd,
        vk::DescriptorSet light_set,
        const mat4f& view,
        std::span<const blob_data> blobs,
        uint32 frame_index
    ) -> void;

    auto set_readback(cluster_readback_level level) -> void;

    [[nodiscard]] auto take_readback() -> std::optional<cluster_readback>;

    [[nodiscard]] auto get_cluster_count() const -> uint32;
    [[nodiscard]] auto get_cap() const -> uint32;

private:
    struct list_frame {
        std::unique_ptr<device_storage_buffer> counts;
        std::unique_ptr<device_storage_buffer> indices;
        std::unique_ptr<storage_buffer> counts_host;
        std::unique_ptr<storage_buffer> indices_host;
        cluster_readback pending{};
        bool pending_valid = false;
    };

    auto create_pipeline_() -> void;
    auto create_params_ubos_() -> void;
    auto rebuild_frame_(uint32 frame_index) -> void;
    auto rebuild_mirrors_(uint32 frame_index) -> void;
    auto harvest_(uint32 frame_index) -> void;
    auto write_params_(const mat4f& view, uint32 blob_count, uint32 frame_index) -> void;

    [[nodiscard]] auto counts_size_() const -> vk::DeviceSize;
    [[nodiscard]] auto indices_size_() const -> vk::DeviceSize;

    vulkan_context* context_;
    deletion_queue* deletion_;
    vk::DescriptorPool descriptor_pool_ = nullptr;

    std::unique_ptr<shader> compute_shader_;
    vk::Pipeline compute_pipeline_                        = nullptr;
    vk::PipelineLayout compute_pipeline_layout_           = nullptr;
    vk::DescriptorSetLayout params_descriptor_set_layout_ = nullptr;
    vk::DescriptorSetLayout light_set_layout_             = nullptr;

    std::array<std::unique_ptr<uniform_buffer>, frames_in_flight> params_ubos_;
    std::array<vk::DescriptorSet, frames_in_flight> params_descriptor_sets_{};

    std::array<vk::DescriptorSet, frames_in_flight> light_sets_{};
    std::array<list_frame, frames_in_flight> lists_{};

    cluster_readback_level readback_ = cluster_readback_level::off;
    std::optional<cluster_readback> ready_;

    std::array<uint64, frames_in_flight> built_{};
    uint64 generation_ = 1;

    gfx::cluster_grid grid_{};
    uint32 cap_           = 16;
    uint32 cluster_count_ = 0;
};

}  // namespace vw::gfx
