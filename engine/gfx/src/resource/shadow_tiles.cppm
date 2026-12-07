module;

#include <cstddef>

export module vw.gfx:resource.shadow_tiles;

import std;

import vw.core;
import :resource.light_source_pool;

export namespace vw::gfx {

inline constexpr int32 shadow_atlas_width   = 8192;
inline constexpr int32 shadow_atlas_height  = 4096;
inline constexpr uint32 shadow_atlas_layers = 2;
inline constexpr int32 shadow_cell          = 64;
inline constexpr uint32 shadow_size_classes = 4;
inline constexpr int32 shadow_cells_x       = shadow_atlas_width / shadow_cell;
inline constexpr int32 shadow_cells_y       = shadow_atlas_height / shadow_cell;
inline constexpr int32 shadow_trace_block   = 8;

namespace shadow_layer {

inline constexpr uint32 world   = 0;
inline constexpr uint32 objects = 1;

}  // namespace shadow_layer

namespace shadow_tile_flag {

inline constexpr uint32 world   = 1U << 0U;
inline constexpr uint32 objects = 1U << 1U;

}  // namespace shadow_tile_flag

[[nodiscard]] constexpr auto shadow_tile_side(
    uint32 size_class
) -> int32 {
    return shadow_cell << size_class;
}

struct shadow_place {
    int32 x           = 0;
    int32 y           = 0;
    uint32 size_class = 0;

    auto operator==(const shadow_place&) const -> bool = default;
};

[[nodiscard]] constexpr auto pack_shadow_place(
    shadow_place place
) -> uint32 {
    return static_cast<uint32>(place.x) | (static_cast<uint32>(place.y) << 8U) |
        (place.size_class << 16U);
}

[[nodiscard]] constexpr auto unpack_shadow_place(
    uint32 packed
) -> shadow_place {
    return {
        .x          = static_cast<int32>(packed & 0xFFU),
        .y          = static_cast<int32>((packed >> 8U) & 0xFFU),
        .size_class = (packed >> 16U) & 0x3U,
    };
}

[[nodiscard]] auto octahedral_encode(vec3f direction) -> vec2f;
[[nodiscard]] auto octahedral_decode(vec2f point) -> vec3f;
[[nodiscard]] auto shadow_texel_direction(int32 side, vec2i texel) -> vec3f;
[[nodiscard]] auto shadow_texel_of(int32 side, vec3f direction) -> vec2i;
[[nodiscard]] auto shadow_wrap_texel(int32 side, vec2i texel) -> vec2i;

struct gpu_shadow_tile {
    alignas(16) vec3f origin;
    float32 range = 0.0F;
    uint32 place  = 0;
    uint32 flags  = 0;
    uint32 spare0 = 0;
    uint32 spare1 = 0;

    auto operator==(const gpu_shadow_tile&) const -> bool = default;
};

static_assert(offsetof(gpu_shadow_tile, origin) == 0);
static_assert(offsetof(gpu_shadow_tile, range) == 12);
static_assert(offsetof(gpu_shadow_tile, place) == 16);
static_assert(offsetof(gpu_shadow_tile, flags) == 20);
static_assert(sizeof(gpu_shadow_tile) == 32);

struct gpu_shadow_job {
    alignas(16) vec3f origin;
    float32 range = 0.0F;
    alignas(16) vec3f skip_low;
    uint32 place = 0;
    alignas(16) vec3f skip_high;
    uint32 layer = 0;
};

static_assert(offsetof(gpu_shadow_job, origin) == 0);
static_assert(offsetof(gpu_shadow_job, range) == 12);
static_assert(offsetof(gpu_shadow_job, skip_low) == 16);
static_assert(offsetof(gpu_shadow_job, place) == 28);
static_assert(offsetof(gpu_shadow_job, skip_high) == 32);
static_assert(offsetof(gpu_shadow_job, layer) == 44);
static_assert(sizeof(gpu_shadow_job) == 48);

struct gpu_shadow_block {
    uint32 job   = 0;
    uint32 block = 0;
};

static_assert(sizeof(gpu_shadow_block) == 8);

[[nodiscard]] auto shadow_range_of(const gpu_light_source& source) -> float32;

class shadow_tile_allocator {
public:
    shadow_tile_allocator();

    [[nodiscard]] auto take(uint32 size_class) -> std::optional<shadow_place>;
    auto give_back(shadow_place place) -> void;

    [[nodiscard]] auto free_cells() const -> uint32 {
        return free_cells_;
    }

private:
    [[nodiscard]] static auto index_of_(shadow_place place) -> uint32;
    [[nodiscard]] static auto place_of_(uint32 index, uint32 size_class) -> shadow_place;

    std::array<std::set<uint32>, shadow_size_classes> free_{};
    uint32 free_cells_ = 0;
};

struct shadow_box {
    vec3f low{};
    vec3f high{};
};

struct shadow_object {
    vec3f low{};
    vec3f high{};
    uint64 pose = 0;
};

struct shadow_settings {
    float32 reach = 384.0F;
    std::array<float32, shadow_size_classes - 1> class_distance{24.0F, 64.0F, 160.0F};
    float32 hysteresis  = 0.12F;
    uint32 texel_budget = 1U << 20U;

    auto operator==(const shadow_settings&) const -> bool = default;
};

struct shadow_atlas_stats {
    uint32 wanted        = 0;
    uint32 placed        = 0;
    uint32 with_objects  = 0;
    uint32 evicted       = 0;
    uint32 unplaced      = 0;
    uint32 world_jobs    = 0;
    uint32 objects_jobs  = 0;
    uint32 waiting       = 0;
    uint64 texels_traced = 0;
    uint32 free_cells    = 0;
    std::array<uint32, shadow_size_classes> by_class{};
};

struct shadow_job_order {
    uint32 record = 0;
    uint32 layer  = 0;
};

[[nodiscard]] auto shadow_class_for(
    float32 distance, std::optional<uint32> current, const shadow_settings& settings
) -> uint32;

class shadow_tile_planner {
public:
    auto plan(
        std::span<const gpu_light_source> records,
        vec3f eye,
        std::span<const shadow_box> changed,
        std::span<const shadow_object> objects,
        const shadow_settings& settings
    ) -> void;

    [[nodiscard]] auto tiles() const -> std::span<const gpu_shadow_tile> {
        return tiles_;
    }

    [[nodiscard]] auto jobs() const -> std::span<const shadow_job_order> {
        return jobs_;
    }

    [[nodiscard]] auto place_of(uint32 record) const -> std::optional<shadow_place>;

    [[nodiscard]] auto get_stats() const -> const shadow_atlas_stats& {
        return stats_;
    }

private:
    struct slot {
        gpu_light_source source{};
        std::optional<shadow_place> place;
        float32 distance   = 0.0F;
        float32 range      = 0.0F;
        uint64 pose        = 0;
        bool wanted        = false;
        bool has_objects   = false;
        bool world_ready   = false;
        bool objects_ready = false;
        bool world_dirty   = true;
        bool objects_dirty = true;
    };

    auto release_(slot& held) -> void;

    std::vector<slot> slots_;
    std::vector<uint32> order_;
    std::vector<gpu_shadow_tile> tiles_;
    std::vector<shadow_job_order> jobs_;
    shadow_tile_allocator allocator_;
    shadow_atlas_stats stats_;
};

}  // namespace vw::gfx
