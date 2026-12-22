export module vw.gfx:render.point_light_set;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::gfx {

inline constexpr uint32 point_light_capacity    = 256;
inline constexpr float32 point_light_half_voxel = 0.5F;
inline constexpr float32 point_light_field_lift = 0.5F;

struct point_light_record {
    vec3f position;
    float32 range = 0.0F;
    vec3f half_size;
    uint32 skip_model = 0;
    float32 weight    = 1.0F;

    auto operator==(const point_light_record&) const -> bool = default;
};

struct point_light_settings {
    uint32 capacity      = point_light_capacity;
    float32 hysteresis   = 1.25F;
    float32 merge_voxels = 1.0F;
    bool enabled         = true;
};

struct point_light_candidate {
    uint64 key = 0;
    vec3f position{};
    float32 range    = 0.0F;
    float32 strength = 0.0F;
    float32 extent   = 0.0F;
    bool reserved    = false;
};

struct point_light_stats {
    uint32 merged     = 0;
    uint32 considered = 0;
    uint32 visible    = 0;
    uint32 selected   = 0;
    uint32 overflow   = 0;
    uint32 reserved   = 0;
};

[[nodiscard]] auto point_light_reach_gain(vec3f half_size) -> float32;
[[nodiscard]] auto point_light_capacity_of(uint32 wanted) -> uint32;

[[nodiscard]] auto point_light_sphere_visible(
    const spatial::frustum& view, vec3f centre, float32 radius
) -> bool;

auto merge_point_lights(
    std::vector<point_light_candidate>& candidates,
    std::vector<point_light_record>& shaped,
    float32 cell,
    float32 voxel_units,
    std::unordered_map<vec3i, uint32>& cells
) -> uint32;

auto select_point_lights(
    std::span<const point_light_candidate> candidates,
    const spatial::frustum& view,
    vec3f eye,
    uint32 capacity,
    float32 hysteresis,
    std::span<const uint64> previous,
    std::vector<uint32>& chosen
) -> point_light_stats;

class point_light_set {
public:
    using world_type = ecs::world;

    point_light_set() = default;

    point_light_set(const point_light_set&)                    = delete;
    auto operator=(const point_light_set&) -> point_light_set& = delete;
    point_light_set(point_light_set&&)                         = delete;
    auto operator=(point_light_set&&) -> point_light_set&      = delete;
    ~point_light_set()                                         = default;

    auto update(world_type& world, const spatial::frustum& view, vec3f eye) -> void;

    [[nodiscard]] auto records() const -> std::span<const point_light_record> {
        return records_;
    }

    [[nodiscard]] auto get_settings() -> point_light_settings& {
        return settings_;
    }

    [[nodiscard]] auto get_settings() const -> const point_light_settings& {
        return settings_;
    }

    [[nodiscard]] auto get_stats() const -> const point_light_stats& {
        return stats_;
    }

private:
    std::vector<point_light_record> records_;
    std::vector<point_light_candidate> candidates_;
    std::vector<point_light_record> shaped_;
    std::vector<uint32> chosen_;
    std::vector<uint64> previous_;
    std::unordered_map<vec3i, uint32> cells_;

    point_light_settings settings_;
    point_light_stats stats_;
};

}  // namespace vw::gfx
