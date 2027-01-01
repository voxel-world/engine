module;

#include <cstddef>

export module vw.gfx:resource.occupancy_clipmap;

import std;

import vw.core;
import :resource.occupancy_layout;
import :frames_in_flight;
import vw.world.content;
import vw.world;
import :gpu_buffers;
import :resource.model_occupancy;
import vulkan;

export namespace vw::gfx {

struct occupancy_params {
    alignas(16) std::array<vec4<int32>, gfx::occupancy_clipmap_layout::level_count> origin;
    alignas(16) std::array<vec4<uint32>, 288> valid;
};

static_assert(offsetof(occupancy_params, valid) == 48);
static_assert(sizeof(occupancy_params) == 4656);
static_assert(gfx::occupancy_clipmap_layout::valid_word_count <= 288 * 4);

struct occupancy_stats {
    uint32 valid_slots    = 0;
    uint32 slot_count     = 0;
    uint32 queued         = 0;
    uint32 packed_frame   = 0;
    uint64 packed_total   = 0;
    uint64 uploaded_bytes = 0;
    float32 pack_ms       = 0.0F;
    float32 pack_peak_ms  = 0.0F;
};

class occupancy_clipmap {
public:
    using layout = gfx::occupancy_clipmap_layout;

    static constexpr int32 sampled_images = layout::level_count + 1;

    occupancy_clipmap(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        const model_occupancy_buffer& model_volumes,
        const material_set& swaying
    );
    ~occupancy_clipmap();

    occupancy_clipmap(const occupancy_clipmap&)                    = delete;
    auto operator=(const occupancy_clipmap&) -> occupancy_clipmap& = delete;
    occupancy_clipmap(occupancy_clipmap&&)                         = delete;
    auto operator=(occupancy_clipmap&&) -> occupancy_clipmap&      = delete;

    auto set_span(occupancy_span span) -> void;
    auto update(ecs::world& world, const vec3f& eye, uint32 frame) -> void;
    auto record_uploads(vk::CommandBuffer cmd, uint32 frame) -> void;
    [[nodiscard]] auto awaiting_edit(vec3i at) const -> bool;

    [[nodiscard]] auto get_descriptor_set_layout() const -> vk::DescriptorSetLayout {
        return set_layout_;
    }

    [[nodiscard]] auto get_descriptor_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sets_[frame];
    }

    [[nodiscard]] auto get_stats() const -> const occupancy_stats& {
        return stats_;
    }

    [[nodiscard]] auto world_units_per_voxel() const -> float32 {
        return units_per_voxel_;
    }

    [[nodiscard]] auto centre_chunk() const -> vec3i {
        return centre_chunk_;
    }

    [[nodiscard]] auto centre_voxel() const -> vec3i {
        return centre_voxel_;
    }

private:
    static constexpr vk::DeviceSize staging_bytes = vk::DeviceSize{2} << 20;
    static constexpr float32 pack_budget_ms       = 0.15F;

    struct slot {
        vec3i chunk{};
        bool assigned = false;
        bool valid    = false;
        bool hollow   = false;
        bool queued   = false;
        bool touched  = false;
    };

    struct image_state {
        vk::Image image         = nullptr;
        vk::DeviceMemory memory = nullptr;
        vk::ImageView view      = nullptr;
        bool readable           = false;
    };

    static constexpr int32 sway_level = layout::level_count - 1;

    struct level_state : image_state {
        vec3i origin{};
        std::vector<slot> slots;
        std::vector<int32> queue;
        std::size_t queue_head = 0;
        uint32 waiting         = 0;
        bool stale             = false;
    };

    struct frame_state {
        std::unique_ptr<buffer> staging;
        uint8* mapped = nullptr;
        std::unique_ptr<uniform_buffer> params;
        bool params_written = false;
        std::array<std::vector<vk::BufferImageCopy>, layout::level_count> copies;
        std::vector<vk::BufferImageCopy> sway_copies;
    };

    auto create_image_(image_state& state, vec3i extent) -> void;
    auto create_images_() -> void;
    auto destroy_image_(image_state& state) -> void;
    auto write_level_images_() -> void;
    auto resize_level_(int32 level, occupancy_span span) -> void;
    [[nodiscard]] auto slot_index_(vec3i chunk, int32 level) const -> int32;
    [[nodiscard]] auto holds_(vec3i chunk, int32 level) const -> bool;
    auto stage_coarser_(
        frame_state& frame, int32 level, vec3i chunk, ::vw::content::model_fill fill
    ) -> void;
    auto record_upload_(
        vk::CommandBuffer cmd,
        image_state& state,
        std::span<const vk::BufferImageCopy> copies,
        vk::Buffer staging
    ) -> void;
    auto create_sets_(const model_occupancy_buffer& model_volumes) -> void;

    auto forget_everything_() -> void;
    auto move_window_(int32 level, vec3i origin) -> void;
    auto touch_(const ecs::occupancy_change& change) -> void;
    auto enqueue_(level_state& state, int32 index) -> void;
    auto pack_queued_(const ecs::world_grid& grid, frame_budget& budget, frame_state& frame)
        -> void;
    [[nodiscard]] auto read_chunk_(const ecs::world_grid& grid, vec3i chunk)
        -> ::vw::content::model_fill;
    auto stage_(frame_state& frame, int32 level, slot& held, ::vw::content::model_fill fill)
        -> void;
    auto stage_sway_(frame_state& frame, const slot& held, ::vw::content::model_fill fill) -> void;
    [[nodiscard]] auto has_room_for_(int32 level) const -> bool;
    [[nodiscard]] auto coarsest_slot_(vec3i chunk) -> slot&;
    auto write_params_(frame_state& frame) -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;

    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};

    occupancy_span span_ = occupancy_span::near;
    std::array<level_state, layout::level_count> levels_;
    image_state sway_;
    const material_set* swaying_;
    std::array<frame_state, frames_in_flight> frames_;

    const ecs::world_grid* grid_ = nullptr;
    uint64 seen_serial_          = 0;
    uint64 seen_edit_            = 0;
    std::vector<uint8> motion_only_;
    float32 units_per_voxel_ = 1.0F;
    vec3i centre_chunk_{};
    vec3i centre_voxel_{};

    std::vector<ecs::occupancy_change> touched_;
    std::size_t touched_head_ = 0;
    vk::DeviceSize staged_    = 0;

    occupancy_params params_{};
    uint32 frames_behind_ = frames_in_flight;
    auto mark_(level_state& state, int32 level, std::size_t index, bool known, bool hollow) -> void;

    std::unique_ptr<::vw::content::voxel_occupancy> scratch_;
    std::unique_ptr<::vw::content::voxel_occupancy> sway_scratch_;
    bool sways_ = false;
    occupancy_stats stats_;
};

}  // namespace vw::gfx
