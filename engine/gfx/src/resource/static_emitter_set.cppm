export module vw.gfx:resource.static_emitter_set;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource.emitter_tree;
import :resource.light_tree;
import :resource.mirrored_array;
import :resource.occupancy_clipmap;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

struct emitter_range {
    uint32 offset   = 0;
    uint32 capacity = 0;

    auto operator==(const emitter_range&) const -> bool = default;
};

class emitter_range_allocator {
public:
    [[nodiscard]] auto take(uint32 count) -> emitter_range;
    auto give_back(emitter_range range) -> void;

    [[nodiscard]] auto span() const -> uint32 {
        return span_;
    }

    [[nodiscard]] static auto capacity_for(uint32 count) -> uint32;

private:
    static constexpr uint32 class_count = 31;

    [[nodiscard]] static auto class_of_(uint32 capacity) -> uint32;

    uint32 span_ = 0;
    std::array<std::vector<uint32>, class_count> free_{};
};

struct static_emitter_stats {
    uint32 chunks        = 0;
    uint32 lit_chunks    = 0;
    uint32 nodes         = 0;
    uint32 faces         = 0;
    uint32 node_span     = 0;
    uint32 face_span     = 0;
    uint32 building      = 0;
    uint32 waiting       = 0;
    uint32 uploaded      = 0;
    uint64 built         = 0;
    uint64 pages_scanned = 0;
};

class static_emitter_set {
public:
    using world_type = ecs::world;

    static constexpr int32 radius_chunks     = 4;
    static constexpr uint32 first_nodes      = 4096;
    static constexpr uint32 first_faces      = 16384;
    static constexpr uint32 staged_nodes     = 8192;
    static constexpr uint32 staged_faces     = 65536;
    static constexpr uint32 builds_in_flight = 64;
    static constexpr uint32 checks_per_frame = 128;

    static_assert((radius_chunks * 2) + 1 <= light_tree_table_side);

    static_emitter_set(
        vulkan_context& context,
        deletion_queue& deletion,
        vw::task_executor& jobs,
        const voxel_catalog& voxels,
        vk::DescriptorPool descriptor_pool
    );
    ~static_emitter_set();

    static_emitter_set(const static_emitter_set&)                    = delete;
    auto operator=(const static_emitter_set&) -> static_emitter_set& = delete;
    static_emitter_set(static_emitter_set&&)                         = delete;
    auto operator=(static_emitter_set&&) -> static_emitter_set&      = delete;

    auto update(world_type& world, vec3i centre_voxel, std::span<const packed_change> changes)
        -> void;
    auto record_uploads(vk::CommandBuffer cmd, uint32 frame) -> void;

    auto stop() -> void;
    auto wait() -> void;

    [[nodiscard]] auto get_layout() const -> vk::DescriptorSetLayout {
        return layout_;
    }

    [[nodiscard]] auto get_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sets_[frame];
    }

    [[nodiscard]] auto view() const -> light_tree_view;

    [[nodiscard]] auto get_stats() const -> const static_emitter_stats& {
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
        emitter_range nodes{};
        emitter_range faces{};
        shared_tree tree;
        std::optional<vw::content::model_snapshot> basis;
        uint64 revision    = 0;
        uint64 boundary    = 0;
        bool built         = false;
        bool building      = false;
        bool queued        = false;
        uint32 shown_nodes = 0;
        uint32 shown_faces = 0;
    };

    struct pending_build {
        vec3i chunk{};
        uint64 revision = 0;
        uint64 boundary = 0;
        vw::content::model_snapshot snapshot;
        std::future<std::pair<shared_tree, uint32>> result;
    };

    auto create_set_() -> void;
    auto bind_(uint32 frame) -> void;
    auto build_(build_job& job) -> void;
    auto refocus_(const ecs::world_grid& grid, vec3i eye_chunk) -> void;
    auto note_(const ecs::world_grid& grid, vec3i chunk) -> void;
    auto sweep_(const ecs::world_grid& grid) -> void;
    auto start_builds_(const ecs::world_grid& grid) -> void;
    auto collect_builds_(const ecs::world_grid& grid) -> void;
    auto show_(vec3i chunk, chunk_slot& slot) -> void;
    auto hide_(vec3i chunk, chunk_slot& slot) -> void;
    auto release_(vec3i chunk, chunk_slot& slot) -> void;
    auto write_header_() -> void;

    [[nodiscard]] auto in_reach_(vec3i chunk) const -> bool;
    [[nodiscard]] static auto key_of_(vec3i chunk) -> uint64;
    [[nodiscard]] static auto chunk_of_(uint64 key) -> vec3i;

    vulkan_context* context_;
    const voxel_catalog* voxels_;
    vk::DescriptorPool descriptor_pool_ = nullptr;
    vk::DescriptorSetLayout layout_     = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};
    std::array<std::array<vk::Buffer, 3>, frames_in_flight> bound_{};

    mirrored_array<uint32> table_;
    mirrored_array<gpu_emitter_node> nodes_;
    mirrored_array<uint32> faces_;
    emitter_range_allocator node_ranges_;
    emitter_range_allocator face_ranges_;
    emitter_tree_layout layout_scratch_;

    std::unordered_map<uint64, chunk_slot> slots_;
    std::deque<vec3i> waiting_;
    std::vector<pending_build> pending_;
    vec3i eye_chunk_{};
    bool focused_       = false;
    int32 sweep_cursor_ = 0;

    vw::task_group<build_job> jobs_;

    static_emitter_stats stats_;
};

}  // namespace vw::gfx
