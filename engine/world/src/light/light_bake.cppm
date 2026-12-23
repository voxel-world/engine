export module vw.world:light.bake;

import std;

import vw.core;
import vw.world.content;
import :light.column;
import :grid;

export namespace vw::ecs {

struct light_bake_source {
    vec3i chunk{};
    ::vw::content::model_revision revision = 0;
};

struct light_bake_request {
    vec2i coord{};
    int32 bottom = 0;
    std::array<std::vector<::vw::content::model_view>, 9> stacks;
    std::vector<::vw::content::model_revision> revisions;
    std::vector<light_bake_source> neighbours;
    std::vector<::vw::content::model_snapshot> held;
};

struct light_bake_result {
    vec2i coord{};
    int32 bottom = 0;
    std::vector<::vw::content::light_field> fields;
    std::vector<::vw::content::model_revision> revisions;
    std::vector<light_bake_source> neighbours;
};

struct sky_bake_scratch {
    std::array<std::vector<::vw::content::voxel_occupancy>, 9> held{};
    std::array<std::vector<const ::vw::content::voxel_occupancy*>, 9> pointers{};
    light_column_scratch flood{};
};

[[nodiscard]] auto bake_sky_stacks(
    const std::array<std::vector<::vw::content::model_view>, 9>& stacks, sky_bake_scratch& space
) -> std::vector<::vw::content::light_field>;

struct light_settings {
    uint32 voxels_per_tick   = 65536;
    uint32 columns_in_flight = 8;
};

class light_baker {
public:
    static constexpr uint32 concurrent_bakes = 4;

    explicit light_baker(task_executor& jobs);
    ~light_baker();

    light_baker(const light_baker&)                    = delete;
    auto operator=(const light_baker&) -> light_baker& = delete;
    light_baker(light_baker&&)                         = delete;
    auto operator=(light_baker&&) -> light_baker&      = delete;

    auto request(light_bake_request job) -> bool;
    auto close() -> void;
    auto wait() -> void;

    [[nodiscard]] auto try_pop() -> std::optional<light_bake_result>;
    [[nodiscard]] auto is_pending(vec2i coord) const -> bool;
    [[nodiscard]] auto pending_count() const -> uint32;
    [[nodiscard]] auto latency() const -> std::pair<float32, float32>;

private:
    using worker_scratch = sky_bake_scratch;

    struct bake_job {
        vec2i coord{};
        int32 bottom = 0;
        std::array<std::vector<::vw::content::model_view>, 9> stacks;
        std::vector<::vw::content::model_revision> revisions;
        std::vector<light_bake_source> neighbours;
    };

    auto bake_(bake_job& job) -> void;
    [[nodiscard]] auto take_scratch_() -> std::unique_ptr<worker_scratch>;
    auto return_scratch_(std::unique_ptr<worker_scratch> space) -> void;

    std::vector<std::unique_ptr<worker_scratch>> idle_scratch_;
    std::mutex scratch_mutex_;
    std::queue<light_bake_result> completed_;
    mutable std::mutex completed_mutex_;
    std::unordered_set<vec2i> pending_;
    std::unordered_map<vec2i, std::vector<::vw::content::model_snapshot>> held_;
    mutable std::mutex stats_mutex_;
    latency_histogram latency_;
    task_group<bake_job> jobs_;
};

class light_relight {
public:
    auto note_cell(vec3i voxel) -> void;
    auto run(world_grid& grid, const light_settings& settings) -> uint32;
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
        ::vw::content::light_field* field = nullptr;
        bool loaded                       = false;
        bool above_top                    = false;
    };

    [[nodiscard]] auto place_of_(world_grid& grid, vec3i voxel) -> const place&;
    [[nodiscard]] auto level_(world_grid& grid, vec3i voxel) -> std::optional<uint8>;
    [[nodiscard]] auto voxel_(world_grid& grid, vec3i at) -> voxel;
    auto put_(world_grid& grid, vec3i voxel, uint8 level) -> void;
    auto check_(world_grid& grid, vec3i voxel) -> void;
    auto dim_(world_grid& grid, uint32& consumed, uint32 budget) -> void;
    auto brighten_(world_grid& grid, uint32& consumed, uint32 budget) -> void;
    auto settle_touched_() -> void;

    std::deque<scan> scans_;
    std::deque<dimming> dimming_;
    std::deque<vec3i> brightening_;
    std::vector<::vw::content::light_field*> touched_;
    place cached_;
};

}  // namespace vw::ecs
