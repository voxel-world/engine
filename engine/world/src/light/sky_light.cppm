export module vw.world:light.sky;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

inline constexpr int32 sky_reach   = light_range_max;
inline constexpr uint8 sky_falloff = light_level_step;

struct sky_light_source {
    ::vw::content::model_view voxels{};
    bool solid = false;
    std::shared_ptr<const ::vw::content::model_draft> stationary{};
};

// см. docs/architecture/world.md#свет-мира
struct sky_light_input {
    static constexpr std::size_t middle_chunk  = 13;
    static constexpr std::size_t middle_column = 4;

    vec3i chunk{};
    std::array<sky_light_source, 27> around{};
    std::array<::vw::content::top_map_ptr, 9> tops{};

    [[nodiscard]] static constexpr auto chunk_index(
        vec3i step
    ) -> std::size_t {
        return static_cast<std::size_t>(((step.y + 1) * 9) + ((step.z + 1) * 3) + step.x + 1);
    }

    [[nodiscard]] static constexpr auto column_index(
        vec2i step
    ) -> std::size_t {
        return static_cast<std::size_t>(((step.y + 1) * 3) + step.x + 1);
    }
};

struct sky_light_scratch {
    std::vector<uint8> levels;
    std::vector<uint64> solid;
    std::vector<uint64> open;
    std::array<std::vector<int32>, light_range_max + 1> buckets;
    ::vw::content::voxel_occupancy voxels;
};

[[nodiscard]] auto open_tops() -> const ::vw::content::top_map_ptr&;
[[nodiscard]] auto shut_tops() -> const ::vw::content::top_map_ptr&;

[[nodiscard]] auto uniform_sky(std::span<const ::vw::content::top_map_ptr, 9> tops, int32 chunk_y)
    -> std::optional<uint8>;

[[nodiscard]] auto build_sky_light(const sky_light_input& input, sky_light_scratch& scratch)
    -> ::vw::content::light_field;

struct sky_light_arrival {
    vec3i chunk{};
    ::vw::content::light_field field;
};

struct sky_light_stats {
    uint64 built    = 0;
    float64 work_ms = 0.0;
    float32 max_ms  = 0.0F;
};

// см. docs/architecture/world.md#свет-мира
class sky_light_builder {
public:
    explicit sky_light_builder(task_executor& jobs);
    ~sky_light_builder();

    sky_light_builder(const sky_light_builder&)                    = delete;
    auto operator=(const sky_light_builder&) -> sky_light_builder& = delete;

    auto request(sky_light_input input, std::vector<::vw::content::model_snapshot> held) -> bool;
    [[nodiscard]] auto try_pop() -> std::optional<sky_light_arrival>;
    auto wait_idle() -> void;

    [[nodiscard]] auto pending_count() const -> uint32 {
        return static_cast<uint32>(held_.size());
    }

    [[nodiscard]] auto stats() const -> sky_light_stats;

private:
    auto build_(const sky_light_input& input) -> void;
    [[nodiscard]] auto take_scratch_() -> std::unique_ptr<sky_light_scratch>;

    struct held_input {
        sky_light_input input;
        std::vector<::vw::content::model_snapshot> models;
    };

    std::unordered_map<vec3i, held_input> held_;
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<sky_light_scratch>> idle_scratch_;
    std::deque<sky_light_arrival> completed_;
    sky_light_stats stats_;
    task_group<const sky_light_input*> jobs_;
};

}  // namespace vw::ecs
