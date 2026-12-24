export module vw.world:storage.column_reader;
import :generation.tile_builder;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct chunk_arrival {
    vec3i coord{};
    std::optional<terrain_chunk_draft> chunk{};
    bool failed = false;
};

struct tops_arrival {
    vec2i column{};
    ::vw::content::top_map_ptr tops{};
};

struct column_reader_stats {
    uint64 columns_read  = 0;
    uint64 chunks_read   = 0;
    uint64 known_air     = 0;
    uint64 deferred      = 0;
    uint64 failures      = 0;
    uint32 pending       = 0;
    float32 last_read_us = 0.0F;
};

[[nodiscard]] auto decode_stored_chunk(
    const ::vw::content::column_data& column, vec3i chunk, int32 world_units_per_voxel
) -> std::expected<std::optional<terrain_chunk_draft>, ::vw::content::store_error>;

struct column_request {
    vec2i column{};
    ::vw::content::level_set levels{};
    bool tops = false;
};

// см. docs/architecture/world.md#резидентность
class column_reader {
public:
    column_reader(
        std::shared_ptr<::vw::content::world_store> store,
        task_executor& jobs,
        int32 world_units_per_voxel = default_world_units_per_voxel
    );
    ~column_reader();

    column_reader(const column_reader&)                    = delete;
    auto operator=(const column_reader&) -> column_reader& = delete;
    column_reader(column_reader&&)                         = delete;
    auto operator=(column_reader&&) -> column_reader&      = delete;

    auto request(const column_request& wanted) -> uint32;
    auto wait_idle() -> void;

    [[nodiscard]] auto try_pop() -> std::optional<chunk_arrival>;
    [[nodiscard]] auto try_pop_tops() -> std::optional<tops_arrival>;
    [[nodiscard]] auto is_pending(vec3i chunk) const -> bool;
    [[nodiscard]] auto tops_pending(vec2i column) const -> bool;
    [[nodiscard]] auto pending_count() const -> uint32;
    [[nodiscard]] auto stats() const -> column_reader_stats;

    [[nodiscard]] auto store() const -> const std::shared_ptr<::vw::content::world_store>& {
        return store_;
    }

private:
    auto read_(const column_request& wanted) -> void;
    auto finish_(std::vector<chunk_arrival> arrivals, std::optional<tops_arrival> tops) -> void;

    struct resume_gate {
        std::mutex mutex;
        bool open = true;
    };

    std::shared_ptr<::vw::content::world_store> store_;
    int32 units_;
    mutable std::mutex mutex_;
    std::unordered_set<vec3i> pending_;
    std::unordered_set<vec2i> pending_tops_;
    std::deque<chunk_arrival> completed_;
    std::deque<tops_arrival> completed_tops_;
    column_reader_stats stats_;
    std::shared_ptr<resume_gate> gate_ = std::make_shared<resume_gate>();
    task_group<column_request> jobs_;
};

}  // namespace vw::ecs
