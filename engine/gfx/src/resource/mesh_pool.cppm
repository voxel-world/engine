export module vw.gfx:mesh_pool;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :meshing;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

struct mesh_gen_stats {
    uint64 chunks      = 0;
    uint64 quads       = 0;
    float32 total_ms   = 0.0f;
    float32 mean_us    = 0.0f;
    float32 p50_us     = 0.0f;
    float32 p99_us     = 0.0f;
    float32 max_us     = 0.0f;
    uint32 queue_depth = 0;
    uint32 queue_peak  = 0;
    uint32 held        = 0;
    uint32 held_peak   = 0;
    uint64 blind       = 0;
    uint64 partial     = 0;
    std::array<uint64, spatial::cube::face_count> missing{};
};

class mesh_pool final {
public:
    explicit mesh_pool(const voxel_catalog& catalog, vw::task_executor& jobs);
    ~mesh_pool();

    mesh_pool(const mesh_pool&)                    = delete;
    auto operator=(const mesh_pool&) -> mesh_pool& = delete;
    mesh_pool(mesh_pool&&)                         = delete;
    auto operator=(mesh_pool&&) -> mesh_pool&      = delete;

    auto stop_gen_threads() -> void;
    auto wait_for_generation() -> void;
    [[nodiscard]] auto has(mesh_version version, int32 lod_step = 1) const -> bool;
    [[nodiscard]] auto is_pending(mesh_version version, int32 lod_step = 1) const -> bool;
    [[nodiscard]] auto request_mesh(
        vw::content::model model,
        const std::shared_ptr<vw::content::chunk_volume>& chunk_ptr,
        mesh_options opts = {}
    ) -> bool;
    [[nodiscard]] auto get(mesh_version version, int32 lod_step = 1) const -> const mesh*;
    auto remove(mesh_version version) -> void;
    auto invalidate_boundary(mesh_version version, uint64 revision) -> void;
    auto evict(mesh_version version, int32 lod_step = 1) -> void;
    auto process_completed(uint32 max_meshes) -> void;
    [[nodiscard]] auto get_pending_count() const -> uint32;
    [[nodiscard]] auto get_gen_stats() const -> mesh_gen_stats;
    [[nodiscard]] auto get_task_stats() const -> vw::task_group_stats {
        return generation_jobs_.get_stats();
    }

private:
    static constexpr uint32 no_slot = std::numeric_limits<uint32>::max();

    struct mesh_generation_task {
        vw::content::model_view voxels;
        std::unique_ptr<const vw::content::model_boundary> boundary;
        std::promise<mesh> promise;
        mesh_options opts;
        bool terrain = false;
    };

    struct pending_mesh {
        uint32 slot = no_slot;
        vw::content::model_snapshot snapshot;
        std::shared_ptr<const vw::content::model_draft> stationary;
        std::future<mesh> result;
    };

    struct mesh_slot {
        mesh_version version{};
        int32 level              = 0;
        uint32 next              = no_slot;
        bool live                = false;
        uint64 boundary_revision = 0;
        bool has_mesh            = false;
        mesh data;
        vw::content::model model;
        std::weak_ptr<vw::content::chunk_volume> chunk_ref;
        uint32 pending = no_slot;
    };

    auto generate_(mesh_generation_task& task, mesh_generation_storage& storage) -> void;
    auto sweep_orphaned_() -> void;
    auto record_chunk_(uint64 elapsed_ns, uint64 quads) -> void;

    [[nodiscard]] auto bucket_of_(vw::content::model_id id) const -> std::size_t;
    [[nodiscard]] auto slot_of_(mesh_version version, int32 step) const -> uint32;
    [[nodiscard]] auto acquire_slot_(mesh_version version, int32 step) -> uint32;
    auto grow_index_() -> void;
    auto release_slot_(uint32 slot_index) -> void;
    auto drop_mesh_(mesh_slot& slot) -> void;
    auto detach_pending_(mesh_slot& slot) -> void;
    auto release_pending_(uint32 pending_index) -> void;

    const voxel_catalog* catalog_;

    std::vector<mesh_slot> slots_;
    std::vector<uint32> buckets_;
    std::vector<uint32> free_slots_;
    std::vector<pending_mesh> pending_;
    uint32 pending_count_ = 0;
    uint32 held_          = 0;

    vw::task_group<mesh_generation_task> generation_jobs_;
    std::vector<mesh_generation_storage> storage_;
    std::size_t sweep_cursor_                             = 0;
    static constexpr std::size_t sweep_slots_per_frame_   = 512;
    static constexpr std::size_t sweep_orphans_per_frame_ = 32;

    mutable std::mutex stats_mutex_;
    vw::latency_histogram gen_latency_;
    uint64 gen_quads_        = 0;
    uint64 blind_requests_   = 0;
    uint64 partial_requests_ = 0;
    std::array<uint64, spatial::cube::face_count> missing_faces_{};
    uint32 held_peak_ = 0;
};

}  // namespace vw::gfx
