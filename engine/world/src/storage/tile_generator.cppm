export module vw.world:storage.tile_generator;
import :terrain.generator;
import :terrain.column;
import :storage.column_source;
import :storage.column_cache;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

inline constexpr int32 tile_ring = 1;

// см. docs/architecture/world.md#хранилище-мира
class tile_decorator {
public:
    virtual ~tile_decorator() = default;

    virtual auto decorate(::vw::content::tile_coord tile, std::span<terrain_column_draft> columns)
        -> void = 0;
};

struct tile_generator_stats {
    uint64 tiles_generated  = 0;
    uint64 columns_loaded   = 0;
    uint64 ring_from_files  = 0;
    uint64 ring_from_cache  = 0;
    uint64 ring_generated   = 0;
    uint64 inner_from_cache = 0;
    uint64 dropped_chunks   = 0;
    uint64 failures         = 0;
    uint64 columns_deferred = 0;
    float32 last_tile_ms    = 0.0F;
    float32 max_tile_ms     = 0.0F;
    column_cache_stats cache{};
};

class tile_generator final : public column_source {
public:
    tile_generator(
        std::shared_ptr<::vw::content::world_store> store,
        std::unique_ptr<terrain_generator> generator,
        int32 world_units_per_voxel = default_world_units_per_voxel,
        uint64 cache_limit          = column_cache::default_limit
    );
    ~tile_generator() override;

    tile_generator(const tile_generator&)                    = delete;
    auto operator=(const tile_generator&) -> tile_generator& = delete;

    auto set_decorator(std::shared_ptr<tile_decorator> decorator) -> void;

    [[nodiscard]] auto load(vec2i coord, const resubmit& again) -> column_load_result override;

    [[nodiscard]] auto stats() const -> tile_generator_stats;
    [[nodiscard]] auto store() const -> const std::shared_ptr<::vw::content::world_store>& {
        return store_;
    }
    [[nodiscard]] auto has_generator() const -> bool {
        return generator_ != nullptr;
    }

private:
    [[nodiscard]] auto read_column_(const ::vw::content::tile_image& image, vec2i coord)
        -> std::unique_ptr<terrain_column_draft>;
    [[nodiscard]] auto generate_tile_(::vw::content::tile_coord tile) -> std::
        expected<std::shared_ptr<const ::vw::content::tile_image>, ::vw::content::store_error>;
    [[nodiscard]] auto ring_column_(vec2i coord) -> std::vector<terrain_chunk_draft>;
    [[nodiscard]] auto inner_column_(vec2i coord) -> std::vector<terrain_chunk_draft>;
    [[nodiscard]] auto run_generator_(vec2i coord) -> std::vector<terrain_chunk_draft>;
    [[nodiscard]] auto decode_cached_(std::span<const cached_chunk> chunks, vec2i coord)
        -> std::vector<terrain_chunk_draft>;
    auto remember_column_(vec2i coord, const std::vector<terrain_chunk_draft>& chunks) -> void;
    auto bake_sky_(std::span<std::vector<terrain_chunk_draft>> grid) -> void;
    auto count_(uint64 tile_generator_stats::* field, uint64 amount = 1) -> void;

    std::shared_ptr<::vw::content::world_store> store_;
    std::unique_ptr<terrain_generator> generator_;
    std::shared_ptr<tile_decorator> decorator_;
    int32 units_;
    column_cache cache_;

    std::mutex building_mutex_;
    std::unordered_map<::vw::content::tile_coord, std::vector<vec2i>> building_;

    mutable std::mutex stats_mutex_;
    tile_generator_stats stats_;

    struct resume_gate {
        std::mutex mutex;
        bool open = true;
    };
    std::shared_ptr<resume_gate> gate_ = std::make_shared<resume_gate>();
};

}  // namespace vw::ecs
