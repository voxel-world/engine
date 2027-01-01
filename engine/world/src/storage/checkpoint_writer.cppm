export module vw.world:storage.checkpoint_writer;
import :grid;
import :storage.chunk_metadata;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct chunk_signature {
    uint64 voxels   = 0;
    uint64 cover    = 0;
    uint64 extra    = 0;
    uint64 activity = 0;

    auto operator==(const chunk_signature&) const -> bool = default;
};

struct checkpoint_stats {
    uint64 chunks_saved   = 0;
    uint64 chunks_erased  = 0;
    uint64 tiles_written  = 0;
    uint64 failures       = 0;
    uint64 checkpoints    = 0;
    uint32 captured       = 0;
    uint32 queued         = 0;
    uint32 tracked        = 0;
    float32 last_write_ms = 0.0F;
    float32 max_write_ms  = 0.0F;
    float32 last_frame_ms = 0.0F;
    float32 max_frame_ms  = 0.0F;
};

// см. docs/architecture/world.md#хранилище-мира
class checkpoint_writer {
public:
    using fixtures_of = std::function<std::vector<::vw::content::fixture_record>(vec3i)>;
    using extra_of    = std::function<uint64(vec3i)>;

    static constexpr float32 default_interval_seconds = 60.0F;

    checkpoint_writer(std::shared_ptr<::vw::content::world_store> store, task_executor& jobs);
    ~checkpoint_writer();

    checkpoint_writer(const checkpoint_writer&)                    = delete;
    auto operator=(const checkpoint_writer&) -> checkpoint_writer& = delete;

    auto set_fixture_source(fixtures_of records, extra_of signature) -> void;
    auto set_interval(float32 seconds) -> void;

    auto adopt(const world_grid& grid, vec3i chunk) -> void;
    auto track(vec3i chunk) -> void;
    auto step(const world_grid& grid, frame_budget& budget, float32 dt) -> void;
    auto flush_chunk(const world_grid& grid, vec3i chunk) -> void;
    auto flush_all(const world_grid& grid) -> void;
    auto forget(vec3i chunk) -> void;
    auto wait() -> void;

    [[nodiscard]] auto in_checkpoint() const -> bool;
    [[nodiscard]] auto stats() const -> checkpoint_stats;
    [[nodiscard]] auto store() const -> const std::shared_ptr<::vw::content::world_store>& {
        return store_;
    }

private:
    struct saved_chunk {
        uint16 slot = 0;
        ::vw::content::model_view voxels;
        ::vw::content::cover_layer cover;
        std::vector<::vw::content::fixture_record> fixtures;
        chunk_metadata metadata;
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

    struct pending_tile {
        tile_job job;
        std::vector<::vw::content::model_snapshot> held;
        bool ready = false;
    };

    struct finished_job {
        uint64 serial = 0;
        ::vw::content::tile_coord tile{};
        std::vector<uint16> failed_slots;
    };

    using tile_marks = std::unordered_map<uint16, chunk_signature>;

    [[nodiscard]] auto signature_(const world_grid& grid, vec3i coord) const -> chunk_signature;
    [[nodiscard]] auto stored_(vec3i coord) -> chunk_signature*;
    auto check_chunk_(const world_grid& grid, vec3i coord) -> bool;
    auto begin_checkpoint_() -> void;
    auto visit_tiles_(const world_grid& grid, budget_slice& slice) -> void;
    auto mark_ready_(::vw::content::tile_coord tile) -> void;
    auto capture_(const world_grid& grid, vec3i coord, chunk_signature now) -> void;
    auto capture_column_(const world_grid& grid, vec3i coord) -> void;
    auto note_frame_(std::chrono::steady_clock::time_point started, bool fresh) -> void;
    auto submit_ready_() -> void;
    auto write_(tile_job& job) -> void;
    auto release_finished_() -> void;

    std::shared_ptr<::vw::content::world_store> store_;
    fixtures_of fixtures_;
    extra_of extra_;
    float32 interval_ = default_interval_seconds;
    float32 waited_   = 0.0F;

    std::unordered_map<::vw::content::tile_coord, tile_marks> tracked_;
    std::vector<::vw::content::tile_coord> tiles_left_;
    std::optional<::vw::content::tile_coord> tile_now_;
    std::vector<uint16> slots_left_;
    std::unordered_map<::vw::content::tile_coord, pending_tile> pending_;
    std::unordered_map<uint64, std::vector<::vw::content::model_snapshot>> held_;
    uint64 next_serial_ = 1;
    std::mutex finished_mutex_;
    std::vector<finished_job> finished_;

    mutable std::mutex stats_mutex_;
    checkpoint_stats stats_;
    std::atomic<uint32> queued_{0};
    task_group<tile_job> jobs_;
};

}  // namespace vw::ecs
