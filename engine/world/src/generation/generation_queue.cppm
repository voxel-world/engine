export module vw.world:generation.queue;
import :generation.tile_builder;
import :generation.column;
import :generation.levels;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct tile_arrival {
    ::vw::content::tile_coord tile{};
    bool known     = false;
    bool generated = false;
    ::vw::content::tile_directory directory{};
};

struct generation_stats {
    uint64 tiles_generated   = 0;
    uint64 tiles_read        = 0;
    uint64 regions_planned   = 0;
    uint64 regions_read      = 0;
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
class generation_queue {
public:
    generation_queue(
        std::shared_ptr<::vw::content::world_store> store,
        generation_levels levels,
        task_executor& jobs,
        int32 world_units_per_voxel = default_world_units_per_voxel
    );
    ~generation_queue();

    generation_queue(const generation_queue&)                    = delete;
    auto operator=(const generation_queue&) -> generation_queue& = delete;
    generation_queue(generation_queue&&)                         = delete;
    auto operator=(generation_queue&&) -> generation_queue&      = delete;

    auto request(::vw::content::tile_coord tile) -> bool;
    auto wait_idle() -> void;

    [[nodiscard]] auto try_pop() -> std::optional<tile_arrival>;
    [[nodiscard]] auto is_pending(::vw::content::tile_coord tile) const -> bool;
    [[nodiscard]] auto pending_count() const -> uint32;
    [[nodiscard]] auto stats() const -> generation_stats;

    [[nodiscard]] auto store() const -> const std::shared_ptr<::vw::content::world_store>& {
        return store_;
    }

    [[nodiscard]] auto has_generator() const -> bool {
        return levels_.tiles != nullptr;
    }

    [[nodiscard]] auto executor() const -> task_executor& {
        return *executor_;
    }

    [[nodiscard]] auto world_units_per_voxel() const -> int32 {
        return units_;
    }

private:
    enum class job_stage : uint8 { probe, region, column, encode, seal };

    static constexpr std::size_t kept_regions = 64;

    struct tile_build;

    struct resume_gate {
        std::mutex mutex;
        bool open = true;
    };

    struct region_slot {
        std::shared_ptr<const planned_region> ready{};
        std::vector<std::shared_ptr<tile_build>> waiting{};
        uint64 used = 0;
    };

    struct job {
        job_stage stage = job_stage::probe;
        ::vw::content::tile_coord tile{};
        std::shared_ptr<tile_build> build{};
        int32 index                     = 0;
        ::vw::content::region_id region = ::vw::content::void_region;
    };

    auto run_(job& work) -> void;
    auto probe_(::vw::content::tile_coord tile) -> void;
    auto column_(const std::shared_ptr<tile_build>& build, int32 index) -> void;
    auto region_(::vw::content::region_id region) -> void;
    auto want_region_(::vw::content::region_id region, const std::shared_ptr<tile_build>& build)
        -> void;
    auto trim_regions_() -> void;
    auto arrive_region_(const std::shared_ptr<tile_build>& build) -> void;
    auto encode_(tile_build& build, int32 index, terrain_column_draft column) -> void;
    auto seal_(tile_build& build) -> void;
    auto submit_(job work) -> void;
    auto finish_(tile_arrival arrival) -> void;
    auto fail_(::vw::content::tile_coord tile, ::vw::content::store_error error) -> void;

    [[nodiscard]] auto plan_of_(::vw::content::region_id region)
        -> std::expected<::vw::content::region_plan, ::vw::content::store_error>;
    [[nodiscard]] auto run_generator_(const tile_build& build, vec2i coord) -> terrain_column_draft;
    auto spend_(job_stage stage, std::chrono::steady_clock::time_point since) -> void;
    auto count_(uint64 generation_stats::* field, uint64 amount = 1) -> void;

    std::shared_ptr<::vw::content::world_store> store_;
    generation_levels levels_;
    task_executor* executor_;
    int32 units_;

    mutable std::mutex mutex_;
    std::unordered_set<::vw::content::tile_coord> pending_;
    std::deque<tile_arrival> completed_;
    generation_stats stats_;

    std::mutex regions_mutex_;
    std::unordered_map<::vw::content::region_id, region_slot> regions_;
    uint64 region_clock_ = 0;

    std::shared_ptr<resume_gate> gate_ = std::make_shared<resume_gate>();
    task_group<job> jobs_;
};

}  // namespace vw::ecs
