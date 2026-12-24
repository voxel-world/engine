export module vw.world:storage.chunk_reader;
import :terrain.generator;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct chunk_arrival {
    vec3i coord{};
    std::optional<terrain_chunk_draft> chunk{};
    bool failed = false;
};

struct chunk_reader_stats {
    uint64 chunks_read   = 0;
    uint64 known_air     = 0;
    uint64 deferred      = 0;
    uint64 failures      = 0;
    uint32 pending       = 0;
    float32 last_read_us = 0.0F;
};

[[nodiscard]] auto decode_stored_chunk(
    const ::vw::content::tile_image& image, vec3i chunk, int32 world_units_per_voxel
) -> std::expected<std::optional<terrain_chunk_draft>, ::vw::content::store_error>;

// см. docs/architecture/world.md#резидентность
class chunk_reader {
public:
    chunk_reader(
        std::shared_ptr<::vw::content::world_store> store,
        task_executor& jobs,
        int32 world_units_per_voxel = default_world_units_per_voxel
    );
    ~chunk_reader();

    chunk_reader(const chunk_reader&)                    = delete;
    auto operator=(const chunk_reader&) -> chunk_reader& = delete;
    chunk_reader(chunk_reader&&)                         = delete;
    auto operator=(chunk_reader&&) -> chunk_reader&      = delete;

    auto request(vec3i chunk) -> bool;
    auto wait_idle() -> void;

    [[nodiscard]] auto try_pop() -> std::optional<chunk_arrival>;
    [[nodiscard]] auto is_pending(vec3i chunk) const -> bool;
    [[nodiscard]] auto pending_count() const -> uint32;
    [[nodiscard]] auto stats() const -> chunk_reader_stats;

    [[nodiscard]] auto store() const -> const std::shared_ptr<::vw::content::world_store>& {
        return store_;
    }

private:
    auto read_(vec3i chunk) -> void;
    auto finish_(chunk_arrival arrival) -> void;

    struct resume_gate {
        std::mutex mutex;
        bool open = true;
    };

    std::shared_ptr<::vw::content::world_store> store_;
    int32 units_;
    mutable std::mutex mutex_;
    std::unordered_set<vec3i> pending_;
    std::deque<chunk_arrival> completed_;
    chunk_reader_stats stats_;
    std::shared_ptr<resume_gate> gate_ = std::make_shared<resume_gate>();
    task_group<vec3i> jobs_;
};

}  // namespace vw::ecs
