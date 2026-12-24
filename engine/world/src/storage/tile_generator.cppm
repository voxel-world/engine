export module vw.world:storage.tile_generator;
import :terrain.generator;
import :terrain.column;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

// см. docs/architecture/world.md#хранилище-мира
class tile_decorator {
public:
    virtual ~tile_decorator() = default;

    virtual auto decorate(::vw::content::tile_coord tile, std::span<terrain_column_draft> columns)
        -> void = 0;
};

struct tile_arrival {
    ::vw::content::tile_coord tile{};
    bool known     = false;
    bool generated = false;
    ::vw::content::tile_directory directory{};
};

struct tile_generator_stats {
    uint64 tiles_generated   = 0;
    uint64 tiles_read        = 0;
    uint64 columns_generated = 0;
    uint64 dropped_chunks    = 0;
    uint64 failures          = 0;
    uint32 pending           = 0;
    float32 last_tile_ms     = 0.0F;
    float32 max_tile_ms      = 0.0F;
    std::array<float64, 5> stage_ms{};
    float64 generator_ms    = 0.0;
    uint64 generated_chunks = 0;
};

// см. docs/architecture/world.md#резидентность
class tile_generator {
public:
    tile_generator(
        std::shared_ptr<::vw::content::world_store> store,
        std::unique_ptr<terrain_generator> generator,
        task_executor& jobs,
        int32 world_units_per_voxel = default_world_units_per_voxel
    );
    ~tile_generator();

    tile_generator(const tile_generator&)                    = delete;
    auto operator=(const tile_generator&) -> tile_generator& = delete;
    tile_generator(tile_generator&&)                         = delete;
    auto operator=(tile_generator&&) -> tile_generator&      = delete;

    auto set_decorator(std::shared_ptr<tile_decorator> decorator) -> void;

    auto request(::vw::content::tile_coord tile) -> bool;
    auto wait_idle() -> void;

    [[nodiscard]] auto try_pop() -> std::optional<tile_arrival>;
    [[nodiscard]] auto is_pending(::vw::content::tile_coord tile) const -> bool;
    [[nodiscard]] auto pending_count() const -> uint32;
    [[nodiscard]] auto stats() const -> tile_generator_stats;

    [[nodiscard]] auto store() const -> const std::shared_ptr<::vw::content::world_store>& {
        return store_;
    }

    [[nodiscard]] auto has_generator() const -> bool {
        return generator_ != nullptr;
    }

    [[nodiscard]] auto executor() const -> task_executor& {
        return *executor_;
    }

    [[nodiscard]] auto world_units_per_voxel() const -> int32 {
        return units_;
    }

private:
    enum class job_stage : uint8 { probe, column, decorate, encode, seal };

    struct tile_build;

    struct job {
        job_stage stage = job_stage::probe;
        ::vw::content::tile_coord tile{};
        std::shared_ptr<tile_build> build{};
        int32 index = 0;
    };

    auto run_(job& work) -> void;
    auto probe_(::vw::content::tile_coord tile) -> void;
    auto column_(const std::shared_ptr<tile_build>& build, int32 index) -> void;
    auto decorate_(const std::shared_ptr<tile_build>& build) -> void;
    auto encode_(const std::shared_ptr<tile_build>& build, int32 index) -> void;
    auto seal_(tile_build& build) -> void;
    auto submit_(job work) -> void;
    auto finish_(tile_arrival arrival) -> void;
    auto fail_(::vw::content::tile_coord tile, ::vw::content::store_error error) -> void;

    [[nodiscard]] auto run_generator_(vec2i coord) -> terrain_column_draft;
    auto count_(uint64 tile_generator_stats::* field, uint64 amount = 1) -> void;

    std::shared_ptr<::vw::content::world_store> store_;
    std::unique_ptr<terrain_generator> generator_;
    std::shared_ptr<tile_decorator> decorator_;
    task_executor* executor_;
    int32 units_;

    mutable std::mutex mutex_;
    std::unordered_set<::vw::content::tile_coord> pending_;
    std::deque<tile_arrival> completed_;
    tile_generator_stats stats_;

    task_group<job> jobs_;
};

}  // namespace vw::ecs
