export module vw.world:light.sky;

import std;

import vw.core;
import vw.world.content;
import :light.sky_column;
import :grid;

export namespace vw::ecs {

struct sky_bake_source {
    vec3i chunk{};
    ::vw::content::model_revision revision = 0;
};

struct sky_bake_request {
    vec2i coord{};
    int32 bottom = 0;
    std::array<std::vector<::vw::content::model_view>, 9> stacks;
    std::vector<::vw::content::model_revision> revisions;
    std::vector<sky_bake_source> neighbours;
    std::vector<::vw::content::model_snapshot> held;
};

struct sky_bake_result {
    vec2i coord{};
    int32 bottom = 0;
    std::vector<::vw::content::light_field> fields;
    std::vector<::vw::content::model_revision> revisions;
    std::vector<sky_bake_source> neighbours;
};

struct sky_light_settings {
    uint32 voxels_per_tick   = 65536;
    uint32 columns_in_flight = 8;
};

struct sky_light_stats {
    uint64 baked_columns   = 0;
    uint32 baking          = 0;
    uint32 waiting         = 0;
    uint64 relit_voxels    = 0;
    uint32 relight_backlog = 0;
    float32 bake_p50_us    = 0.0F;
    float32 bake_p99_us    = 0.0F;
};

class sky_light_baker {
public:
    explicit sky_light_baker(task_executor& jobs);
    ~sky_light_baker();

    sky_light_baker(const sky_light_baker&)                    = delete;
    auto operator=(const sky_light_baker&) -> sky_light_baker& = delete;
    sky_light_baker(sky_light_baker&&)                         = delete;
    auto operator=(sky_light_baker&&) -> sky_light_baker&      = delete;

    auto request(sky_bake_request job) -> bool;
    auto close() -> void;
    auto wait() -> void;

    [[nodiscard]] auto try_pop() -> std::optional<sky_bake_result>;
    [[nodiscard]] auto is_pending(vec2i coord) const -> bool;
    [[nodiscard]] auto pending_count() const -> uint32;
    [[nodiscard]] auto latency() const -> std::pair<float32, float32>;

private:
    struct worker_scratch {
        std::array<std::vector<::vw::content::voxel_occupancy>, 9> held;
        std::array<std::vector<const ::vw::content::voxel_occupancy*>, 9> pointers;
        sky_light_scratch flood;
    };

    struct bake_job {
        vec2i coord{};
        int32 bottom = 0;
        std::array<std::vector<::vw::content::model_view>, 9> stacks;
        std::vector<::vw::content::model_revision> revisions;
        std::vector<sky_bake_source> neighbours;
    };

    auto bake_(uint32 worker, bake_job& job) -> void;

    std::vector<std::unique_ptr<worker_scratch>> scratch_;
    std::queue<sky_bake_result> completed_;
    mutable std::mutex completed_mutex_;
    std::unordered_set<vec2i> pending_;
    std::unordered_map<vec2i, std::vector<::vw::content::model_snapshot>> held_;
    mutable std::mutex stats_mutex_;
    latency_histogram latency_;
    task_group<bake_job> jobs_;
};

class sky_relight {
public:
    auto note_cell(vec3i voxel) -> void;
    auto run(world_grid& grid, const sky_light_settings& settings) -> uint32;
    auto clear() -> void;

    [[nodiscard]] auto backlog() const -> uint32;

private:
    struct dimming {
        vec3i at{};
        uint8 level = 0;
    };

    struct scan {
        vec3i low{};
        vec3i high{};
        vec3i cursor{};
    };

    struct place {
        vec3i chunk{std::numeric_limits<int32>::min()};
        ::vw::content::model_view voxels;
        ::vw::content::light_field* sky = nullptr;
        bool loaded                     = false;
        bool above_top                  = false;
    };

    [[nodiscard]] auto place_of_(world_grid& grid, vec3i voxel) -> const place&;
    [[nodiscard]] auto level_(world_grid& grid, vec3i voxel) -> std::optional<uint8>;
    [[nodiscard]] auto solid_(world_grid& grid, vec3i voxel) -> bool;
    auto put_(world_grid& grid, vec3i voxel, uint8 level) -> void;
    auto check_(world_grid& grid, vec3i voxel) -> void;
    auto settle_touched_() -> void;

    std::deque<scan> scans_;
    std::deque<dimming> dimming_;
    std::deque<vec3i> brightening_;
    std::vector<::vw::content::light_field*> touched_;
    place cached_;
};

}  // namespace vw::ecs
