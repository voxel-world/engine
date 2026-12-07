module;

#include <cstddef>

export module vw.gfx:resource.light_source_pool;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource.emitter_tree;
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

inline constexpr uint32 cluster = 0;
inline constexpr uint32 point   = 1;

}  // namespace light_source_kind

struct gpu_light_source {
    alignas(16) vec3f low;
    uint32 kind = 0;
    alignas(16) vec3f high;
    float32 reach = 0.0F;
    alignas(16) vec3f centre;
    float32 power = 0.0F;
    alignas(16) vec3f radiance;
    uint32 voxels = 0;

    auto operator==(const gpu_light_source&) const -> bool = default;
};

static_assert(offsetof(gpu_light_source, low) == 0);
static_assert(offsetof(gpu_light_source, kind) == 12);
static_assert(offsetof(gpu_light_source, high) == 16);
static_assert(offsetof(gpu_light_source, reach) == 28);
static_assert(offsetof(gpu_light_source, centre) == 32);
static_assert(offsetof(gpu_light_source, power) == 44);
static_assert(offsetof(gpu_light_source, radiance) == 48);
static_assert(offsetof(gpu_light_source, voxels) == 60);
static_assert(sizeof(gpu_light_source) == 64);

[[nodiscard]] auto light_source_of(const emitter_cluster& cluster, vec3i chunk, uint8 falloff)
    -> gpu_light_source;

[[nodiscard]] auto light_source_reach(const gpu_light_source& source) -> float32;
[[nodiscard]] auto light_source_centre(const gpu_light_source& source) -> vec3f;

[[nodiscard]] auto emitter_level_for(int32 chunk_distance) -> uint32;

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
    static constexpr uint32 class_count = 9;

    [[nodiscard]] static auto class_of_(uint32 capacity) -> uint32;

    uint32 span_ = 0;
    std::array<std::vector<uint32>, class_count> free_{};
};

struct light_source_stats {
    uint32 span           = 0;
    uint32 capacity       = 0;
    uint32 chunks         = 0;
    uint32 lit_chunks     = 0;
    uint32 clusters       = 0;
    uint32 building       = 0;
    uint32 waiting        = 0;
    uint32 dynamic_lights = 0;
    uint32 uploaded       = 0;
    uint64 built          = 0;
    uint64 pages_scanned  = 0;
    std::array<uint32, emitter_level_count> chunks_at_level{};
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

    auto update(world_type& world, vec3i centre_voxel, std::span<const packed_change> changes)
        -> void;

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
    using shared_tree = std::shared_ptr<const emitter_tree>;

    struct build_job {
        vw::content::model_view voxels;
        vw::content::model_view basis;
        std::shared_ptr<const vw::content::model_boundary> boundary;
        shared_tree previous;
        bool bordered = false;
        std::promise<std::pair<shared_tree, uint32>> promise;
    };

    struct chunk_slot {
        light_range range{};
        shared_tree tree;
        std::optional<vw::content::model_snapshot> basis;
        uint64 revision = 0;
        uint64 boundary = 0;
        uint32 count    = 0;
        uint32 level    = 0;
        bool built      = false;
        bool building   = false;
        bool queued     = false;
    };

    struct pending_build {
        vec3i chunk{};
        uint64 revision = 0;
        uint64 boundary = 0;
        vw::content::model_snapshot snapshot;
        std::future<std::pair<shared_tree, uint32>> result;
    };

    auto build_(build_job& job) -> void;
    auto move_window_(const ecs::world_grid& grid, vec3i origin) -> void;
    auto note_(const ecs::world_grid& grid, vec3i chunk) -> void;
    auto sweep_(const ecs::world_grid& grid) -> void;
    auto start_builds_(const ecs::world_grid& grid) -> void;
    auto collect_builds_(const ecs::world_grid& grid) -> void;
    auto refocus_(vec3i eye_chunk) -> void;
    auto show_(vec3i chunk, chunk_slot& slot) -> void;
    auto forget_(chunk_slot& slot) -> void;
    auto free_range_(chunk_slot& slot) -> void;
    auto release_(chunk_slot& slot) -> void;
    auto write_(uint32 index, const gpu_light_source& source) -> void;
    auto gather_dynamic_(world_type& world, const ecs::world_grid& grid) -> void;
    auto grow_(uint32 needed) -> void;

    [[nodiscard]] auto in_window_(vec3i chunk) const -> bool;
    [[nodiscard]] auto level_of_(vec3i chunk) const -> uint32;
    [[nodiscard]] static auto key_of_(vec3i chunk) -> uint64;
    [[nodiscard]] static auto chunk_of_(uint64 key) -> vec3i;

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
    vec3i eye_chunk_{};
    bool placed_        = false;
    bool focused_       = false;
    int32 sweep_cursor_ = 0;

    vw::task_group<build_job> jobs_;

    light_source_stats stats_;
};

}  // namespace vw::gfx
