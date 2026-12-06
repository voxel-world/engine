module;

#include <cstddef>

export module vw.gfx:resource.light_source_pool;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource.occupancy_layout;
import :resource.occupancy_clipmap;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

inline constexpr int32 light_window_chunks = occupancy_clipmap_layout::window_chunks(0).x;

static_assert(
    occupancy_clipmap_layout::window_chunks(0).y == light_window_chunks &&
    occupancy_clipmap_layout::window_chunks(0).z == light_window_chunks
);

namespace light_source_kind {

inline constexpr uint32 box   = 0;
inline constexpr uint32 point = 1;

}  // namespace light_source_kind

struct gpu_light_source {
    alignas(16) vec3f low;
    uint32 shape = 0;
    alignas(16) vec3f radiance;
    float32 reach = 0.0F;

    auto operator==(const gpu_light_source&) const -> bool = default;
};

static_assert(offsetof(gpu_light_source, low) == 0);
static_assert(offsetof(gpu_light_source, shape) == 12);
static_assert(offsetof(gpu_light_source, radiance) == 16);
static_assert(offsetof(gpu_light_source, reach) == 28);
static_assert(sizeof(gpu_light_source) == 32);

inline constexpr uint32 light_shape_size_bits  = 6;
inline constexpr uint32 light_shape_open_shift = 18;
inline constexpr uint32 light_shape_kind_shift = 24;

[[nodiscard]] constexpr auto pack_light_shape(
    vec3i size, uint8 open_faces, uint32 kind
) -> uint32 {
    constexpr uint32 mask = (1U << light_shape_size_bits) - 1U;
    return (static_cast<uint32>(size.x - 1) & mask) |
        ((static_cast<uint32>(size.y - 1) & mask) << light_shape_size_bits) |
        ((static_cast<uint32>(size.z - 1) & mask) << (2 * light_shape_size_bits)) |
        (uint32{open_faces} << light_shape_open_shift) | (kind << light_shape_kind_shift);
}

[[nodiscard]] constexpr auto light_shape_size(
    uint32 shape
) -> vec3i {
    constexpr uint32 mask = (1U << light_shape_size_bits) - 1U;
    return {
        static_cast<int32>((shape & mask) + 1U),
        static_cast<int32>(((shape >> light_shape_size_bits) & mask) + 1U),
        static_cast<int32>(((shape >> (2 * light_shape_size_bits)) & mask) + 1U),
    };
}

[[nodiscard]] constexpr auto light_shape_open(
    uint32 shape
) -> uint8 {
    return static_cast<uint8>((shape >> light_shape_open_shift) & 0x3FU);
}

[[nodiscard]] constexpr auto light_shape_kind(
    uint32 shape
) -> uint32 {
    return (shape >> light_shape_kind_shift) & 0x3U;
}

struct light_source_look {
    vec3f lamp_colour{1.0F, 0.86F, 0.62F};
    float32 intensity       = 16.0F;
    float32 tint_saturation = 0.6F;
    float32 reach_per_level = 1.5F;

    auto operator==(const light_source_look&) const -> bool = default;
};

[[nodiscard]] auto light_source_of(
    const ::vw::content::area_light& light,
    vec3i chunk,
    const color_catalog& colors,
    const light_source_look& look
) -> gpu_light_source;

[[nodiscard]] auto light_source_reach(const gpu_light_source& source) -> float32;
[[nodiscard]] auto light_source_centre(const gpu_light_source& source) -> vec3f;

struct light_range {
    uint32 offset   = 0;
    uint32 capacity = 0;

    auto operator==(const light_range&) const -> bool = default;
};

class light_range_allocator {
public:
    explicit light_range_allocator(
        uint32 reserved = 0
    )
        : span_{reserved} {}

    [[nodiscard]] auto take(uint32 count) -> light_range;
    auto give_back(light_range range) -> void;

    [[nodiscard]] auto span() const -> uint32 {
        return span_;
    }

    [[nodiscard]] static auto capacity_for(uint32 count) -> uint32;

private:
    static constexpr uint32 class_count = 7;

    [[nodiscard]] static auto class_of_(uint32 capacity) -> uint32;

    uint32 span_ = 0;
    std::array<std::vector<uint32>, class_count> free_{};
};

struct light_source_stats {
    uint32 span           = 0;
    uint32 capacity       = 0;
    uint32 chunks         = 0;
    uint32 lit_chunks     = 0;
    uint32 boxes          = 0;
    uint32 coarse_chunks  = 0;
    uint32 building       = 0;
    uint32 waiting        = 0;
    uint32 dynamic_lights = 0;
    uint32 uploaded       = 0;
    uint64 built          = 0;
};

class light_source_pool {
public:
    using world_type = ecs::world;

    static constexpr uint32 dynamic_capacity = 256;
    static constexpr uint32 first_capacity   = 4096;
    static constexpr uint32 staged_records   = 8192;
    static constexpr uint32 builds_in_flight = 64;
    static constexpr uint32 checks_per_frame = 128;

    light_source_pool(
        vulkan_context& context,
        deletion_queue& deletion,
        vw::task_executor& jobs,
        const voxel_catalog& voxels,
        vk::DescriptorPool descriptor_pool,
        vk::DescriptorSetLayout set_layout
    );
    ~light_source_pool();

    light_source_pool(const light_source_pool&)                    = delete;
    auto operator=(const light_source_pool&) -> light_source_pool& = delete;
    light_source_pool(light_source_pool&&)                         = delete;
    auto operator=(light_source_pool&&) -> light_source_pool&      = delete;

    auto update(
        world_type& world,
        vec3i centre_voxel,
        std::span<const packed_change> changes,
        const light_source_look& look
    ) -> void;

    auto record_uploads(vk::CommandBuffer cmd, uint32 frame) -> void;

    auto stop() -> void;
    auto wait() -> void;

    [[nodiscard]] auto get_descriptor_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sets_[frame];
    }

    [[nodiscard]] auto get_sets() const -> std::span<const vk::DescriptorSet> {
        return sets_;
    }

    [[nodiscard]] auto span() const -> uint32 {
        return ranges_.span();
    }

    [[nodiscard]] auto mirror() const -> std::span<const gpu_light_source> {
        return std::span{mirror_}.first(ranges_.span());
    }

    [[nodiscard]] auto get_stats() const -> const light_source_stats& {
        return stats_;
    }

private:
    using built_lights = std::vector<vw::content::area_light>;

    struct build_job {
        vw::content::model_view voxels;
        std::shared_ptr<const vw::content::model_boundary> boundary;
        std::promise<built_lights> promise;
    };

    struct chunk_slot {
        light_range range{};
        uint32 count    = 0;
        uint64 revision = 0;
        uint64 boundary = 0;
        bool built      = false;
        bool building   = false;
        bool queued     = false;
        bool coarse     = false;
    };

    struct pending_build {
        vec3i chunk{};
        uint64 revision = 0;
        uint64 boundary = 0;
        vw::content::model_snapshot snapshot;
        std::future<built_lights> result;
    };

    auto build_(uint32 worker, build_job& job) -> void;
    auto move_window_(const ecs::world_grid& grid, vec3i origin) -> void;
    auto note_(const ecs::world_grid& grid, vec3i chunk) -> void;
    auto sweep_(const ecs::world_grid& grid) -> void;
    auto start_builds_(const ecs::world_grid& grid) -> void;
    auto collect_builds_(const ecs::world_grid& grid, const light_source_look& look) -> void;
    auto place_(
        vec3i chunk,
        chunk_slot& slot,
        std::span<const vw::content::area_light> lights,
        const light_source_look& look
    ) -> void;
    auto forget_(chunk_slot& slot) -> void;
    auto free_range_(chunk_slot& slot) -> void;
    auto release_(chunk_slot& slot) -> void;
    auto write_(uint32 index, const gpu_light_source& source) -> void;
    auto gather_dynamic_(world_type& world, const ecs::world_grid& grid) -> void;
    auto grow_(uint32 needed) -> void;

    [[nodiscard]] auto in_window_(vec3i chunk) const -> bool;
    [[nodiscard]] static auto key_of_(vec3i chunk) -> uint64;

    vulkan_context* context_;
    deletion_queue* deletion_;
    const voxel_catalog* voxels_;
    vk::DescriptorPool descriptor_pool_ = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};
    std::array<vk::Buffer, frames_in_flight> bound_{};

    std::unique_ptr<device_storage_buffer> records_;
    std::unique_ptr<device_storage_buffer> moved_from_;
    uint32 moved_count_ = 0;

    std::array<std::unique_ptr<buffer>, frames_in_flight> staging_;
    std::array<gpu_light_source*, frames_in_flight> staged_{};

    light_range_allocator ranges_{dynamic_capacity};
    std::vector<gpu_light_source> mirror_;
    std::vector<uint32> dirty_;
    std::vector<uint8> dirty_mark_;
    uint32 dynamic_used_ = 0;

    std::unordered_map<uint64, chunk_slot> slots_;
    std::deque<vec3i> waiting_;
    std::vector<pending_build> pending_;
    vec3i origin_{};
    bool placed_        = false;
    int32 sweep_cursor_ = 0;
    light_source_look look_{};

    std::vector<vw::content::emitter_surface> surfaces_;
    vw::task_group<build_job> jobs_;

    light_source_stats stats_;
};

}  // namespace vw::gfx
