export module vw.world:storage.chunk_saver;
import :grid;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct chunk_signature {
    uint64 voxels = 0;
    uint64 cover  = 0;
    uint64 extra  = 0;

    auto operator==(const chunk_signature&) const -> bool = default;
};

struct chunk_saver_stats {
    uint64 chunks_saved   = 0;
    uint64 chunks_erased  = 0;
    uint64 tiles_written  = 0;
    uint64 failures       = 0;
    uint32 dirty          = 0;
    uint32 queued         = 0;
    uint32 tracked        = 0;
    float32 last_write_ms = 0.0F;
    float32 max_write_ms  = 0.0F;
    float32 last_frame_ms = 0.0F;
    float32 max_frame_ms  = 0.0F;
};

// см. docs/architecture/world.md#хранилище-мира
class chunk_saver {
public:
    using fixtures_of = std::function<std::vector<::vw::content::fixture_record>(vec3i)>;
    using extra_of    = std::function<uint64(vec3i)>;

    static constexpr float32 default_quiet_seconds = 2.0F;

    chunk_saver(std::shared_ptr<::vw::content::world_store> store, task_executor& jobs);
    ~chunk_saver();

    chunk_saver(const chunk_saver&)                    = delete;
    auto operator=(const chunk_saver&) -> chunk_saver& = delete;

    auto set_fixture_source(fixtures_of records, extra_of signature) -> void;
    auto set_quiet_seconds(float32 seconds) -> void;

    auto adopt(const world_grid& grid, vec3i chunk) -> void;
    auto track(vec3i chunk) -> void;
    auto scan(const world_grid& grid, frame_budget& budget, float32 dt) -> void;
    auto flush_chunk(const world_grid& grid, vec3i chunk) -> void;
    auto flush_all(const world_grid& grid) -> void;
    auto forget(vec3i chunk) -> void;
    auto wait() -> void;

    [[nodiscard]] auto stats() const -> chunk_saver_stats;
    [[nodiscard]] auto store() const -> const std::shared_ptr<::vw::content::world_store>& {
        return store_;
    }

private:
    struct saved_chunk {
        uint16 slot = 0;
        ::vw::content::model_view voxels;
        ::vw::content::cover_layer cover;
        std::vector<::vw::content::fixture_record> fixtures;
    };

    struct column_order {
        auto operator()(
            vec2i a, vec2i b
        ) const -> bool {
            return std::tie(a.x, a.y) < std::tie(b.x, b.y);
        }
    };

    struct tile_job {
        ::vw::content::tile_coord tile{};
        uint64 serial = 0;
        std::vector<saved_chunk> chunks;
        std::map<vec2i, ::vw::content::top_map_ptr, column_order> tops;
    };

    struct finished_job {
        uint64 serial = 0;
        ::vw::content::tile_coord tile{};
        std::vector<uint16> failed_slots;
    };

    struct tracked_chunk {
        chunk_signature stored;
        chunk_signature seen;
        float32 changed_at = 0.0F;
    };

    [[nodiscard]] auto signature_(const world_grid& grid, vec3i coord) const -> chunk_signature;
    auto check_chunk_(const world_grid& grid, vec3i coord, bool force) -> void;
    auto capture_(const world_grid& grid, vec3i coord, chunk_signature now) -> void;
    auto capture_column_(const world_grid& grid, vec3i coord) -> void;
    auto note_frame_(std::chrono::steady_clock::time_point started, bool fresh) -> void;
    auto submit_pending_() -> void;
    auto write_(tile_job& job) -> void;
    auto release_finished_() -> void;

    std::shared_ptr<::vw::content::world_store> store_;
    fixtures_of fixtures_;
    extra_of extra_;
    float32 quiet_seconds_ = default_quiet_seconds;
    float32 clock_         = 0.0F;

    std::unordered_map<vec3i, tracked_chunk> tracked_;
    std::vector<vec3i> order_;
    std::size_t cursor_  = 0;
    float32 scan_credit_ = 0.0F;
    std::unordered_map<::vw::content::tile_coord, tile_job> pending_;
    std::unordered_map<::vw::content::tile_coord, std::vector<::vw::content::model_snapshot>>
        pending_held_;
    std::unordered_map<uint64, std::vector<::vw::content::model_snapshot>> held_;
    uint64 next_serial_ = 1;
    std::mutex finished_mutex_;
    std::vector<finished_job> finished_;

    mutable std::mutex stats_mutex_;
    chunk_saver_stats stats_;
    std::atomic<uint32> queued_{0};
    task_group<tile_job> jobs_;
};

}  // namespace vw::ecs
