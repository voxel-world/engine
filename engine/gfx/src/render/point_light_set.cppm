module;

#include <cstddef>

export module vw.gfx:render.point_light_set;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource.mirrored_array;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

inline constexpr uint32 point_light_capacity    = 256;
inline constexpr uint32 point_light_mask_bits   = 32;
inline constexpr float32 point_light_half_voxel = 0.5F;

struct gpu_point_light {
    alignas(16) vec3f position;
    float32 range = 0.0F;
    alignas(16) vec3f half_size;
    uint32 skip_model = 0;

    auto operator==(const gpu_point_light&) const -> bool = default;
};

static_assert(offsetof(gpu_point_light, position) == 0);
static_assert(offsetof(gpu_point_light, range) == 12);
static_assert(offsetof(gpu_point_light, half_size) == 16);
static_assert(offsetof(gpu_point_light, skip_model) == 28);
static_assert(sizeof(gpu_point_light) == 32);

enum class local_light_mode : uint32 {
    tiles,
    reservoir,
};

inline constexpr std::array<std::string_view, 2> local_light_mode_names{"tiles", "reservoir"};

struct point_light_settings {
    local_light_mode mode    = local_light_mode::tiles;
    uint32 capacity          = point_light_capacity;
    float32 hysteresis       = 1.25F;
    float32 min_contribution = 0.002F;
    float32 merge_voxels     = 1.0F;
    uint32 tile_keep         = 16;
    bool enabled             = true;
    bool field_shape         = true;
    bool summed              = true;
    float32 sum_most         = 2.0F;
    float32 bounce           = 0.3F;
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
    uint32 uploaded   = 0;
};

[[nodiscard]] auto point_light_mask_words(uint32 capacity) -> uint32;
[[nodiscard]] auto point_light_reach_gain(vec3f half_size) -> float32;
[[nodiscard]] auto point_light_capacity_of(uint32 wanted) -> uint32;

[[nodiscard]] auto point_light_sphere_visible(
    const spatial::frustum& view, vec3f centre, float32 radius
) -> bool;

auto merge_point_lights(
    std::vector<point_light_candidate>& candidates,
    std::vector<gpu_point_light>& shaped,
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

    point_light_set(vulkan_context& context, deletion_queue& deletion);

    point_light_set(const point_light_set&)                    = delete;
    auto operator=(const point_light_set&) -> point_light_set& = delete;
    point_light_set(point_light_set&&)                         = delete;
    auto operator=(point_light_set&&) -> point_light_set&      = delete;
    ~point_light_set()                                         = default;

    auto update(world_type& world, const spatial::frustum& view, vec3f eye) -> void;
    auto record_uploads(vk::CommandBuffer cmd, uint32 frame) -> void;

    [[nodiscard]] auto get_buffer() const -> vk::Buffer {
        return records_.get_buffer();
    }

    [[nodiscard]] auto count() const -> uint32 {
        return used_;
    }

    [[nodiscard]] auto mask_words() const -> uint32 {
        return point_light_mask_words(settings_.capacity);
    }

    [[nodiscard]] auto mirror() const -> std::span<const gpu_point_light> {
        return records_.mirror().first(used_);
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
    mirrored_array<gpu_point_light> records_;
    std::vector<point_light_candidate> candidates_;
    std::vector<gpu_point_light> shaped_;
    std::vector<uint32> chosen_;
    std::vector<uint64> previous_;
    std::unordered_map<vec3i, uint32> cells_;
    uint32 used_ = 0;

    point_light_settings settings_;
    point_light_stats stats_;
};

}  // namespace vw::gfx
